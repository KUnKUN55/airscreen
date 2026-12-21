#include "diagnostics.h"
#include "settings.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdio>
#include <fstream>

namespace airscreen {
namespace {

constexpr size_t kMaxDiagnosticEntries = 256;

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

} // namespace

const char *severity_name(ErrorSeverity s) {
    switch (s) {
    case ErrorSeverity::Info:
        return "INFO";
    case ErrorSeverity::Recoverable:
        return "RECOVER";
    case ErrorSeverity::Warning:
        return "WARN";
    case ErrorSeverity::Critical:
        return "CRIT";
    case ErrorSeverity::Fatal:
        return "FATAL";
    default:
        return "INFO";
    }
}

Diagnostics &Diagnostics::instance() {
    static Diagnostics inst;
    return inst;
}

Diagnostics::~Diagnostics() {
    close_log();
}

void Diagnostics::close_log() {
    std::lock_guard<std::mutex> lock(log_mu_);
    if (log_stream_) {
        auto *os = static_cast<std::ofstream *>(log_stream_);
        os->flush();
        os->close();
        delete os;
        log_stream_ = nullptr;
    }
}

void Diagnostics::rotate_log_file() {
    close_log();
    std::wstring path = app_data_dir() + L"\\airscreen.log";
    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) &&
        (fad.nFileSizeHigh || fad.nFileSizeLow > 4 * 1024 * 1024)) {
        MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
}

void Diagnostics::log_raw(const char *msg, bool flush) {
    if (!msg) {
        return;
    }
    std::lock_guard<std::mutex> lock(log_mu_);
    auto *os = static_cast<std::ofstream *>(log_stream_);
    if (!os) {
        os = new std::ofstream(log_path(), std::ios::app);
        log_stream_ = os;
    }
    if (os && *os) {
        SYSTEMTIME st = {};
        GetLocalTime(&st);
        char ts[32];
        snprintf(ts, sizeof(ts), "%02u:%02u:%02u.%03u ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
        (*os) << ts << msg << '\n';
        if (flush) {
            os->flush();
        }
    }
}

void Diagnostics::log(ErrorSeverity sev, const char *component, const std::string &msg,
                      const std::string &user_msg) {
    std::string comp = component ? component : "core";
    std::string line = std::string("[") + severity_name(sev) + "][" + comp + "] " + msg;
    {
        std::lock_guard<std::mutex> lock(log_mu_);
        auto *os = static_cast<std::ofstream *>(log_stream_);
        if (!os) {
            os = new std::ofstream(log_path(), std::ios::app);
            log_stream_ = os;
        }
        if (os && *os) {
            SYSTEMTIME st = {};
            GetLocalTime(&st);
            char ts[32];
            snprintf(ts, sizeof(ts), "%02u:%02u:%02u.%03u ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
            (*os) << ts << line << '\n';
            if (sev >= ErrorSeverity::Warning) {
                os->flush();
            }
        }
        DiagnosticEntry entry;
        entry.seq = next_seq_++;
        entry.timestamp_ms = GetTickCount64();
        entry.severity = sev;
        entry.component = comp;
        entry.message = msg;
        entry.user_message = user_msg;
        entries_.push_back(std::move(entry));
        if (entries_.size() > kMaxDiagnosticEntries) {
            entries_.pop_front();
        }
        if (!user_msg.empty() && sev >= ErrorSeverity::Warning) {
            last_user_error_ = user_msg;
        }
    }
}

std::vector<DiagnosticEntry> Diagnostics::recent_entries(size_t max_count) const {
    std::lock_guard<std::mutex> lock(log_mu_);
    std::vector<DiagnosticEntry> out;
    size_t start = entries_.size() > max_count ? entries_.size() - max_count : 0;
    out.reserve(entries_.size() - start);
    for (size_t i = start; i < entries_.size(); ++i) {
        out.push_back(entries_[i]);
    }
    return out;
}

std::string Diagnostics::last_user_error() const {
    std::lock_guard<std::mutex> lock(log_mu_);
    return last_user_error_;
}

void Diagnostics::clear_user_error() {
    std::lock_guard<std::mutex> lock(log_mu_);
    last_user_error_.clear();
}

void Diagnostics::record_video_decode(double decode_ms, int w, int h, bool hw, const char *decoder,
                                      const char *color_space, uint32_t queue_depth) {
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.decode_ms = snap_.decode_ms <= 0.0 ? decode_ms : snap_.decode_ms * 0.85 + decode_ms * 0.15;
    snap_.video_width = w;
    snap_.video_height = h;
    snap_.hw_decode = hw;
    if (decoder) {
        snap_.decoder_name = decoder;
    }
    if (color_space) {
        snap_.color_space = color_space;
    }
    snap_.video_queue_depth = queue_depth;
    ++snap_.video_frames_decoded;
}

void Diagnostics::record_video_render(double render_ms, double present_ms) {
    int64_t now = qpc_us();
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.render_ms = snap_.render_ms <= 0.0 ? render_ms : snap_.render_ms * 0.85 + render_ms * 0.15;
    snap_.present_ms = snap_.present_ms <= 0.0 ? present_ms : snap_.present_ms * 0.85 + present_ms * 0.15;
    if (render_win_start_us_ == 0) {
        render_win_start_us_ = now;
        render_win_frames_ = 1;
    } else {
        ++render_win_frames_;
        int64_t dt = now - render_win_start_us_;
        if (dt >= 1000000) {
            snap_.rendered_fps = (double) render_win_frames_ * 1e6 / (double) dt;
            render_win_start_us_ = now;
            render_win_frames_ = 0;
        }
    }
}

void Diagnostics::record_video_drop(uint64_t count) {
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.video_frames_dropped += count;
}

void Diagnostics::set_gpu_adapter(const std::string &name) {
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.gpu_adapter = name;
}

void Diagnostics::reset_video_stream() {
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.decode_ms = 0.0;
    snap_.incoming_fps = 0.0;
    snap_.rendered_fps = 0.0;
    snap_.video_bitrate_kbps = 0.0;
    snap_.video_queue_depth = 0;
    snap_.video_width = 0;
    snap_.video_height = 0;
    render_win_start_us_ = 0;
    render_win_frames_ = 0;
}

void Diagnostics::record_audio_state(double buffer_ms, double target_ms, uint32_t rebuffers, uint32_t dropped_ms,
                                     int out_rate, const std::string &device) {
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.audio_buffer_ms = buffer_ms;
    snap_.audio_target_ms = target_ms;
    snap_.audio_rebuffers = rebuffers;
    snap_.audio_dropped_ms = dropped_ms;
    snap_.audio_out_rate = out_rate;
    if (!device.empty()) {
        snap_.audio_device = device;
    }
}

void Diagnostics::record_network_state(double jitter_ms, double incoming_fps, double bitrate_kbps,
                                       int quality, uint32_t stalls) {
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.net_jitter_ms = jitter_ms;
    snap_.incoming_fps = incoming_fps;
    snap_.video_bitrate_kbps = bitrate_kbps;
    snap_.net_quality = quality;
    snap_.net_stalls = stalls;
}

void Diagnostics::record_recorder_state(bool active, bool paused, double seconds, double bitrate_kbps,
                                        uint64_t bytes, uint64_t dropped, const std::string &encoder) {
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.rec_active = active;
    snap_.rec_paused = paused;
    snap_.rec_seconds = seconds;
    snap_.rec_bitrate_kbps = bitrate_kbps;
    snap_.rec_bytes = bytes;
    snap_.rec_dropped = dropped;
    snap_.rec_encoder = encoder;
}

void Diagnostics::record_stream_state(bool active, double bitrate_kbps, uint64_t dropped, const std::string &status) {
    std::lock_guard<std::mutex> lock(tel_mu_);
    snap_.stream_active = active;
    snap_.stream_bitrate_kbps = bitrate_kbps;
    snap_.stream_dropped = dropped;
    snap_.stream_status = status;
}

TelemetrySnapshot Diagnostics::snapshot() const {
    std::lock_guard<std::mutex> lock(tel_mu_);
    return snap_;
}

uint32_t Diagnostics::idle_timer_ms(bool window_visible, bool window_foreground) const {
    if (!window_visible) {
        return 1000;
    }
    PowerMode pm = power_mode_.load();
    if (pm == PowerMode::Efficiency) {
        return window_foreground ? 100 : 500;
    }
    if (pm == PowerMode::Balanced) {
        return window_foreground ? 50 : 250;
    }
    return window_foreground ? 33 : 100;
}

int64_t Diagnostics::preview_interval_us() const {
    switch (power_mode_.load()) {
    case PowerMode::Performance:
        return 16666; // ~60 fps preview
    case PowerMode::Efficiency:
        return 66666; // ~15 fps preview
    default:
        return 33333; // ~30 fps preview
    }
}

} // namespace airscreen
