#include "streamer.h"
#include "diagnostics.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <d3d11.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
}

namespace airscreen {
namespace {

constexpr size_t kMaxStreamQueuedVideo = 8;
constexpr int kMaxStreamStaging = 10;
constexpr int kAudioRate = 48000;
constexpr int kAudioChannels = 2;
constexpr int kVideoTimebase = 90000;

int64_t qpc_us() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (int64_t) (now.QuadPart / freq.QuadPart * 1000000 +
                      now.QuadPart % freq.QuadPart * 1000000 / freq.QuadPart);
}

std::string av_err(int err) {
    char es[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, es, sizeof(es));
    return es;
}

void copy_nv12(AVFrame *dst, const uint8_t *y, int yp, const uint8_t *uv, int uvp, int w, int h) {
    for (int r = 0; r < h; ++r) {
        memcpy(dst->data[0] + (size_t) r * dst->linesize[0], y + (size_t) r * yp, (size_t) w);
    }
    for (int r = 0; r < h / 2; ++r) {
        memcpy(dst->data[1] + (size_t) r * dst->linesize[1], uv + (size_t) r * uvp, (size_t) w);
    }
}

bool probe_tcp_localhost(uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return false;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int rc = connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
    if (rc == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) {
        closesocket(s);
        return false;
    }
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    timeval tv = {0, 80000}; // 80ms fast probe
    bool ok = false;
    if (select(0, nullptr, &wfds, nullptr, &tv) > 0) {
        int err = 0;
        int len = sizeof(err);
        getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&err), &len);
        ok = (err == 0);
    }
    closesocket(s);
    return ok;
}

} // namespace

struct Streamer::Out {
    AVFormatContext *fmt = nullptr;
    AVCodecContext *venc = nullptr;
    AVCodecContext *aenc = nullptr;
    AVStream *vst = nullptr;
    AVStream *ast = nullptr;
    AVPacket *pkt = nullptr;
    std::vector<float> audio_fifo;
    int64_t audio_pts = 0;
    int64_t last_vpts = -1;
    int64_t base_us = 0;
    int w = 0, h = 0;
    bool header_written = false;
};

Streamer::Streamer() {
    stats_.status = "Idle";
}

Streamer::~Streamer() {
    stop();
    for (auto &p : pool_) {
        p.first->Release();
        p.second->Release();
    }
    pool_.clear();
    if (ctx_) {
        ctx_->Release();
        ctx_ = nullptr;
    }
}

bool Streamer::validate_url(const std::string &url, std::string *err) {
    auto fail = [&](const std::string &m) {
        if (err) {
            *err = m;
        }
        return false;
    };
    if (url.empty()) {
        return fail("Stream URL is empty.");
    }
    if (url.rfind("rtmp://", 0) == 0 || url.rfind("rtmps://", 0) == 0 || url.rfind("srt://", 0) == 0) {
        return true;
    }
    if (url.rfind("https://", 0) == 0 || url.rfind("whip://", 0) == 0) {
        return fail("WHIP (WebRTC) is not supported in this FFmpeg build. Use RTMP, RTMPS, or SRT.");
    }
    return fail("Unsupported stream URL. Use rtmp://, rtmps://, or srt://.");
}

std::string Streamer::redact_url(const std::string &url) {
    // Strip query params (SRT passphrase) and mask trailing path segment (RTMP stream key)
    std::string out = url;
    size_t q = out.find('?');
    if (q != std::string::npos) {
        out = out.substr(0, q) + "?***";
    }
    size_t scheme = out.find("://");
    size_t start = scheme == std::string::npos ? 0 : scheme + 3;
    size_t last_slash = out.rfind('/');
    if (last_slash != std::string::npos && last_slash > start && last_slash + 1 < out.size()) {
        size_t first_slash = out.find('/', start);
        if (first_slash != std::string::npos && last_slash > first_slash) {
            out = out.substr(0, last_slash + 1) + "****";
        }
    }
    return out;
}

IntegrationStatus Streamer::probe_integrations() {
    IntegrationStatus st;
    // Check Windows 11 Media Foundation Virtual Camera API availability
    HMODULE mf = LoadLibraryW(L"mfsensorgroup.dll");
    if (mf) {
        st.mf_virtual_camera_api = GetProcAddress(mf, "MFCreateVirtualCamera") != nullptr;
        FreeLibrary(mf);
    }
    st.virtual_camera_note =
        st.mf_virtual_camera_api
            ? "Windows 11 Media Foundation Virtual Camera API detected (requires a registered COM media source DLL; "
              "window capture in Zoom/Teams/OBS is ready now with zero driver registration)."
            : "Windows Virtual Camera API (Windows 11+) not present on this OS; share the frameless AirScreen "
              "window directly in Zoom, Teams, Meet, or OBS.";

    st.obs_websocket_reachable = probe_tcp_localhost(4455);
    st.obs_note = st.obs_websocket_reachable
                      ? "OBS Studio WebSocket detected on 127.0.0.1:4455 (Window Capture + SRT/RTMP ingest ready)."
                      : "OBS Studio WebSocket (port 4455) not running. AirScreen's frameless window and local SRT/RTMP "
                        "output work directly as an OBS source.";
    return st;
}

bool Streamer::start(const StreamConfig &cfg) {
    stop();
    std::string err;
    if (!validate_url(cfg.url, &err)) {
        set_status("Error", err);
        return false;
    }
    std::lock_guard<std::mutex> life(life_mu_);
    {
        std::lock_guard<std::mutex> lock(info_mu_);
        cfg_ = cfg;
        stats_ = StreamStats{};
        stats_.active = true;
        stats_.status = "Connecting...";
        start_us_ = qpc_us();
    }
    dropped_ = 0;
    run_ = true;
    active_ = true;
    Diagnostics::instance().log(ErrorSeverity::Info, "stream",
                                "Starting live stream to " + redact_url(cfg.url));
    thread_ = std::thread([this] { worker_loop(); });
    return true;
}

void Streamer::stop() {
    std::lock_guard<std::mutex> life(life_mu_);
    if (!thread_.joinable()) {
        active_ = false;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(q_mu_);
        run_ = false;
    }
    q_cv_.notify_all();
    thread_.join();
    active_ = false;
    {
        std::lock_guard<std::mutex> lock(q_mu_);
        for (auto &it : q_) {
            return_staging(it);
        }
        q_.clear();
        queued_video_ = 0;
    }
    set_status("Idle");
    Diagnostics::instance().record_stream_state(false, 0.0, dropped_, "Idle");
}

StreamStats Streamer::stats() const {
    std::lock_guard<std::mutex> lock(info_mu_);
    StreamStats s = stats_;
    if (s.active && start_us_ > 0) {
        s.seconds = (double) (qpc_us() - start_us_) / 1e6;
        if (s.seconds > 1.0) {
            s.bitrate_kbps = (double) s.bytes_sent * 8.0 / 1000.0 / s.seconds;
        }
    }
    s.frames_dropped = dropped_;
    return s;
}

void Streamer::set_status(const std::string &status, const std::string &err) {
    std::lock_guard<std::mutex> lock(info_mu_);
    stats_.status = status;
    if (!err.empty()) {
        stats_.last_error = err;
    }
}

bool Streamer::take_staging(ID3D11Device *device, int w, int h, Item &it) {
    std::lock_guard<std::mutex> lock(pool_mu_);
    if (w != pool_w_ || h != pool_h_) {
        for (auto &p : pool_) {
            p.first->Release();
            p.second->Release();
        }
        pool_.clear();
        pool_w_ = w;
        pool_h_ = h;
        pool_out_ = 0;
    }
    if (!pool_.empty()) {
        it.staging_y = pool_.back().first;
        it.staging_uv = pool_.back().second;
        pool_.pop_back();
        ++pool_out_;
        return true;
    }
    if (pool_out_ >= kMaxStreamStaging) {
        return false;
    }
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT) w;
    td.Height = (UINT) h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D *y = nullptr, *uv = nullptr;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &y))) {
        return false;
    }
    td.Width = (UINT) (w / 2);
    td.Height = (UINT) (h / 2);
    td.Format = DXGI_FORMAT_R8G8_UNORM;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &uv))) {
        y->Release();
        return false;
    }
    it.staging_y = y;
    it.staging_uv = uv;
    ++pool_out_;
    return true;
}

void Streamer::return_staging(Item &it) {
    if (!it.staging_y) {
        return;
    }
    std::lock_guard<std::mutex> lock(pool_mu_);
    if (it.w == pool_w_ && it.h == pool_h_) {
        --pool_out_;
        pool_.push_back({it.staging_y, it.staging_uv});
    } else {
        it.staging_y->Release();
        it.staging_uv->Release();
    }
    it.staging_y = nullptr;
    it.staging_uv = nullptr;
}

void Streamer::on_canvas(ID3D11Device *device, ID3D11DeviceContext *ctx, ID3D11Texture2D *y, ID3D11Texture2D *uv,
                         int w, int h, int64_t local_time_us) {
    if (!active_.load() || !y || !uv || w <= 0 || h <= 0) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(q_mu_);
        if (!run_ || queued_video_ >= kMaxStreamQueuedVideo) {
            ++dropped_;
            return;
        }
    }
    Item it;
    it.video = true;
    it.pts_us = local_time_us;
    it.w = w;
    it.h = h;
    if (!take_staging(device, w, h, it)) {
        ++dropped_;
        return;
    }
    ctx->CopyResource(it.staging_y, y);
    ctx->CopyResource(it.staging_uv, uv);
    {
        std::lock_guard<std::mutex> plock(pool_mu_);
        if (ctx_ != ctx) {
            if (ctx_) {
                ctx_->Release();
            }
            ctx_ = ctx;
            if (ctx_) {
                ctx_->AddRef();
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(q_mu_);
        ++queued_video_;
        q_.push_back(std::move(it));
    }
    q_cv_.notify_one();
}

void Streamer::on_audio_float(const float *pcm, int frames, int64_t local_time_us) {
    if (!active_.load() || !pcm || frames <= 0) {
        return;
    }
    Item it;
    it.video = false;
    it.pts_us = local_time_us;
    it.fpcm.assign(pcm, pcm + (size_t) frames * kAudioChannels);
    {
        std::lock_guard<std::mutex> lock(q_mu_);
        if (!run_ || q_.size() > 128) {
            return;
        }
        q_.push_back(std::move(it));
    }
    q_cv_.notify_one();
}

bool Streamer::open_stream(int w, int h) {
    close_stream();
    StreamConfig cfg;
    {
        std::lock_guard<std::mutex> lock(info_mu_);
        cfg = cfg_;
    }
    std::string target = cfg.url;
    bool is_srt = (target.rfind("srt://", 0) == 0);
    if (!is_srt && !cfg.stream_key.empty()) {
        if (!target.empty() && target.back() != '/') {
            target += '/';
        }
        target += cfg.stream_key;
    }

    out_ = new Out();
    Out &o = *out_;
    o.w = w;
    o.h = h;
    const char *muxer = is_srt ? "mpegts" : "flv";
    int err = avformat_alloc_output_context2(&o.fmt, nullptr, muxer, target.c_str());
    if (err < 0 || !o.fmt) {
        set_status("Error", "Could not create stream muxer: " + av_err(err));
        return false;
    }

    int fps = cfg.fps <= 30 ? 30 : 60;
    int64_t bitrate = (int64_t) std::clamp(cfg.video_bitrate_kbps, 500, 35000) * 1000;
    int keyint = std::clamp(cfg.keyint_sec, 1, 10) * fps;

    std::vector<std::string> encs;
    if (!cfg.preferred_encoder.empty() && cfg.preferred_encoder != "auto") {
        encs.push_back(cfg.preferred_encoder);
    }
    for (const char *n : {"h264_nvenc", "h264_qsv", "h264_amf", "libx264"}) {
        if (std::find(encs.begin(), encs.end(), n) == encs.end()) {
            encs.emplace_back(n);
        }
    }
    for (const std::string &name : encs) {
        const AVCodec *codec = avcodec_find_encoder_by_name(name.c_str());
        if (!codec) {
            continue;
        }
        AVCodecContext *c = avcodec_alloc_context3(codec);
        c->width = w;
        c->height = h;
        c->pix_fmt = AV_PIX_FMT_NV12;
        c->time_base = AVRational{1, kVideoTimebase};
        c->framerate = AVRational{fps, 1};
        c->gop_size = keyint;
        c->max_b_frames = 0;
        c->bit_rate = bitrate;
        c->rc_max_rate = bitrate;
        c->rc_buffer_size = (int) bitrate;
        c->color_range = AVCOL_RANGE_MPEG;
        c->colorspace = AVCOL_SPC_BT709;
        if (o.fmt->oformat->flags & AVFMT_GLOBALHEADER) {
            c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        AVDictionary *opts = nullptr;
        if (name == "h264_nvenc") {
            av_dict_set(&opts, "preset", "p4", 0);
            av_dict_set(&opts, "tune", "ll", 0);
            av_dict_set(&opts, "rc", "cbr", 0);
            av_dict_set(&opts, "zerolatency", "1", 0);
        } else if (name == "libx264") {
            av_dict_set(&opts, "preset", "veryfast", 0);
            av_dict_set(&opts, "tune", "zerolatency", 0);
        }
        if (avcodec_open2(c, codec, &opts) >= 0) {
            av_dict_free(&opts);
            o.venc = c;
            std::lock_guard<std::mutex> lock(info_mu_);
            stats_.encoder = name;
            break;
        }
        av_dict_free(&opts);
        avcodec_free_context(&c);
    }
    if (!o.venc) {
        set_status("Error", "No H.264 encoder available for streaming.");
        return false;
    }

    o.vst = avformat_new_stream(o.fmt, nullptr);
    avcodec_parameters_from_context(o.vst->codecpar, o.venc);
    o.vst->time_base = o.venc->time_base;

    const AVCodec *acodec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (acodec) {
        AVCodecContext *ac = avcodec_alloc_context3(acodec);
        ac->sample_fmt = AV_SAMPLE_FMT_FLTP;
        ac->sample_rate = kAudioRate;
        av_channel_layout_default(&ac->ch_layout, kAudioChannels);
        ac->bit_rate = std::clamp(cfg.audio_bitrate_kbps, 64, 320) * 1000;
        ac->time_base = AVRational{1, kAudioRate};
        if (o.fmt->oformat->flags & AVFMT_GLOBALHEADER) {
            ac->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }
        if (avcodec_open2(ac, acodec, nullptr) >= 0) {
            o.aenc = ac;
            o.ast = avformat_new_stream(o.fmt, nullptr);
            avcodec_parameters_from_context(o.ast->codecpar, o.aenc);
            o.ast->time_base = o.aenc->time_base;
        } else {
            avcodec_free_context(&ac);
        }
    }

    AVDictionary *io_opts = nullptr;
    av_dict_set(&io_opts, "rw_timeout", "5000000", 0);
    err = avio_open2(&o.fmt->pb, target.c_str(), AVIO_FLAG_WRITE, nullptr, &io_opts);
    av_dict_free(&io_opts);
    if (err < 0) {
        set_status("Reconnecting...", "Could not connect to stream server: " + av_err(err));
        return false;
    }
    err = avformat_write_header(o.fmt, nullptr);
    if (err < 0) {
        set_status("Reconnecting...", "Stream handshake failed: " + av_err(err));
        return false;
    }
    o.header_written = true;
    o.pkt = av_packet_alloc();
    {
        std::lock_guard<std::mutex> lock(info_mu_);
        stats_.connected = true;
        stats_.status = "Live";
        stats_.last_error.clear();
    }
    Diagnostics::instance().record_stream_state(true, 0.0, dropped_, "Live");
    return true;
}

void Streamer::close_stream() {
    if (!out_) {
        return;
    }
    Out &o = *out_;
    if (o.header_written && o.pkt) {
        if (o.venc) {
            write_packets(o.venc, o.vst, true);
        }
        if (o.aenc) {
            write_packets(o.aenc, o.ast, true);
        }
        av_write_trailer(o.fmt);
    }
    if (o.fmt && o.fmt->pb) {
        avio_closep(&o.fmt->pb);
    }
    avformat_free_context(o.fmt);
    avcodec_free_context(&o.venc);
    avcodec_free_context(&o.aenc);
    av_packet_free(&o.pkt);
    delete out_;
    out_ = nullptr;
    std::lock_guard<std::mutex> lock(info_mu_);
    stats_.connected = false;
}

bool Streamer::write_packets(void *codec_ctx, void *stream, bool flush) {
    Out &o = *out_;
    auto *enc = (AVCodecContext *) codec_ctx;
    auto *st = (AVStream *) stream;
    if (flush) {
        avcodec_send_frame(enc, nullptr);
    }
    for (;;) {
        int err = avcodec_receive_packet(enc, o.pkt);
        if (err == AVERROR(EAGAIN) || err == AVERROR_EOF) {
            return true;
        }
        if (err < 0) {
            return false;
        }
        av_packet_rescale_ts(o.pkt, enc->time_base, st->time_base);
        o.pkt->stream_index = st->index;
        int sz = o.pkt->size > 0 ? o.pkt->size : 0;
        err = av_interleaved_write_frame(o.fmt, o.pkt);
        if (err < 0) {
            set_status("Reconnecting...", "Stream write failed: " + av_err(err));
            return false;
        }
        uint64_t total = 0;
        double kbps = 0.0;
        {
            std::lock_guard<std::mutex> lock(info_mu_);
            stats_.bytes_sent += (uint64_t) sz;
            total = stats_.bytes_sent;
            double secs = (double) (qpc_us() - start_us_) / 1e6;
            kbps = secs > 1.0 ? (double) total * 8.0 / 1000.0 / secs : 0.0;
        }
        Diagnostics::instance().record_stream_state(true, kbps, dropped_, "Live");
    }
}

bool Streamer::encode_video(Item &it) {
    if (!out_ || out_->w != it.w || out_->h != it.h) {
        if (!open_stream(it.w, it.h)) {
            close_stream();
            return false;
        }
        out_->base_us = it.pts_us;
    }
    Out &o = *out_;
    AVFrame *f = av_frame_alloc();
    if (!f) {
        return true;
    }
    f->format = AV_PIX_FMT_NV12;
    f->width = it.w;
    f->height = it.h;
    if (av_frame_get_buffer(f, 0) < 0) {
        av_frame_free(&f);
        return true;
    }
    bool ok = false;
    if (it.staging_y && it.staging_uv && ctx_) {
        auto map_read = [&](ID3D11Texture2D *t, D3D11_MAPPED_SUBRESOURCE &m) {
            HRESULT hr;
            while ((hr = ctx_->Map(t, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m)) ==
                   DXGI_ERROR_WAS_STILL_DRAWING) {
                Sleep(1);
            }
            return SUCCEEDED(hr);
        };
        D3D11_MAPPED_SUBRESOURCE my = {}, muv = {};
        if (map_read(it.staging_y, my)) {
            if (map_read(it.staging_uv, muv)) {
                copy_nv12(f, (const uint8_t *) my.pData, (int) my.RowPitch, (const uint8_t *) muv.pData,
                          (int) muv.RowPitch, it.w, it.h);
                ctx_->Unmap(it.staging_uv, 0);
                ok = true;
            }
            ctx_->Unmap(it.staging_y, 0);
        }
    }
    if (!ok) {
        av_frame_free(&f);
        return true;
    }
    int64_t pts = (it.pts_us - o.base_us) * kVideoTimebase / 1000000;
    if (pts <= o.last_vpts) {
        pts = o.last_vpts + 1;
    }
    o.last_vpts = pts;
    f->pts = pts;
    int err = avcodec_send_frame(o.venc, f);
    av_frame_free(&f);
    if (err < 0 && err != AVERROR(EAGAIN)) {
        return false;
    }
    return write_packets(o.venc, o.vst, false);
}

bool Streamer::encode_audio(const float *pcm, int frames, int64_t) {
    if (!out_ || !out_->aenc) {
        return true;
    }
    Out &o = *out_;
    o.audio_fifo.insert(o.audio_fifo.end(), pcm, pcm + (size_t) frames * kAudioChannels);
    const int fs = o.aenc->frame_size > 0 ? o.aenc->frame_size : 1024;
    while (o.audio_fifo.size() >= (size_t) fs * kAudioChannels) {
        AVFrame *f = av_frame_alloc();
        f->format = AV_SAMPLE_FMT_FLTP;
        f->sample_rate = kAudioRate;
        av_channel_layout_default(&f->ch_layout, kAudioChannels);
        f->nb_samples = fs;
        if (av_frame_get_buffer(f, 0) < 0) {
            av_frame_free(&f);
            return true;
        }
        auto *l = (float *) f->data[0];
        auto *r = (float *) f->data[1];
        for (int i = 0; i < fs; ++i) {
            l[i] = std::clamp(o.audio_fifo[(size_t) i * 2], -1.0f, 1.0f);
            r[i] = std::clamp(o.audio_fifo[(size_t) i * 2 + 1], -1.0f, 1.0f);
        }
        o.audio_fifo.erase(o.audio_fifo.begin(), o.audio_fifo.begin() + (ptrdiff_t) fs * kAudioChannels);
        f->pts = o.audio_pts;
        o.audio_pts += fs;
        int err = avcodec_send_frame(o.aenc, f);
        av_frame_free(&f);
        if (err < 0 && err != AVERROR(EAGAIN)) {
            return false;
        }
        if (!write_packets(o.aenc, o.ast, false)) {
            return false;
        }
    }
    return true;
}

void Streamer::worker_loop() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    int backoff_ms = 1000;
    while (run_) {
        Item it;
        bool have = false;
        {
            std::unique_lock<std::mutex> lock(q_mu_);
            q_cv_.wait_for(lock, std::chrono::milliseconds(50), [this] { return !q_.empty() || !run_; });
            if (q_.empty() && !run_) {
                break;
            }
            if (!q_.empty()) {
                it = std::move(q_.front());
                q_.pop_front();
                have = true;
                if (it.video) {
                    --queued_video_;
                }
            }
        }
        if (have) {
            bool ok = true;
            if (it.video) {
                ok = encode_video(it);
            } else {
                ok = encode_audio(it.fpcm.data(), (int) (it.fpcm.size() / kAudioChannels), it.pts_us);
            }
            return_staging(it);
            if (ok) {
                backoff_ms = 1000;
            } else if (run_) {
                close_stream();
                {
                    std::lock_guard<std::mutex> lock(info_mu_);
                    ++stats_.reconnects;
                    stats_.status = "Reconnecting...";
                }
                Diagnostics::instance().record_stream_state(true, 0.0, dropped_, "Reconnecting...");
                for (int waited = 0; waited < backoff_ms && run_; waited += 100) {
                    Sleep(100);
                }
                backoff_ms = (std::min)(backoff_ms * 2, 15000);
            }
        }
    }
    close_stream();
    active_ = false;
}

} // namespace airscreen
