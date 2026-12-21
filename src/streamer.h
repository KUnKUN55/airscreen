#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;

namespace airscreen {

struct StreamConfig {
    std::string url;             // rtmp://..., rtmps://..., or srt://...
    std::string stream_key;      // appended to RTMP/RTMPS URL if non-empty
    int video_bitrate_kbps = 6000;
    int audio_bitrate_kbps = 160;
    int fps = 60;
    int keyint_sec = 2;
    std::string preferred_encoder = "auto";
};

struct StreamStats {
    bool active = false;
    bool connected = false;
    double seconds = 0.0;
    double bitrate_kbps = 0.0;
    uint64_t bytes_sent = 0;
    uint64_t frames_dropped = 0;
    uint32_t reconnects = 0;
    std::string encoder;
    std::string status; // "Idle", "Connecting...", "Live", "Reconnecting...", "Error"
    std::string last_error;
};

struct IntegrationStatus {
    bool mf_virtual_camera_api = false; // Windows 11 MFCreateVirtualCamera present in mfsensorgroup.dll
    bool obs_websocket_reachable = false; // OBS WebSocket port 4455 reachable on localhost
    std::string virtual_camera_note;
    std::string obs_note;
};

// Independent RTMP / RTMPS / SRT live streamer built on FFmpeg libavformat + libavcodec.
// Operates completely independently from Recorder so users can record and stream simultaneously.
class Streamer {
public:
    Streamer();
    ~Streamer();

    bool start(const StreamConfig &cfg);
    void stop();
    bool active() const { return active_.load(); }
    StreamStats stats() const;

    // Validates stream URL scheme (rtmp://, rtmps://, srt://). Rejects unsupported schemes.
    static bool validate_url(const std::string &url, std::string *err = nullptr);
    // Masks stream keys / passphrases for safe display and logging.
    static std::string redact_url(const std::string &url);
    // Probes Windows 11 Virtual Camera API & local OBS WebSocket reachability (evidence-based, zero faking).
    static IntegrationStatus probe_integrations();

    // Render thread (D3D11 lock held): copies canvas NV12 planes into staging pool.
    void on_canvas(ID3D11Device *device, ID3D11DeviceContext *ctx, ID3D11Texture2D *y, ID3D11Texture2D *uv,
                   int w, int h, int64_t local_time_us);
    // Audio sources (48 kHz stereo float, local QPC clock)
    void on_audio_float(const float *pcm, int frames, int64_t local_time_us);

private:
    struct Item {
        bool video = false;
        int64_t pts_us = 0;
        int w = 0, h = 0;
        ID3D11Texture2D *staging_y = nullptr;
        ID3D11Texture2D *staging_uv = nullptr;
        std::vector<float> fpcm;
    };
    struct Out;

    void worker_loop();
    bool open_stream(int w, int h);
    void close_stream();
    bool encode_video(Item &it);
    bool encode_audio(const float *pcm, int frames, int64_t pts_us);
    bool write_packets(void *codec_ctx, void *stream, bool flush);
    bool take_staging(ID3D11Device *device, int w, int h, Item &it);
    void return_staging(Item &it);
    void set_status(const std::string &status, const std::string &err = {});

    std::mutex life_mu_;
    std::atomic<bool> active_{false};
    std::atomic<bool> run_{false};
    std::thread thread_;

    mutable std::mutex q_mu_;
    std::condition_variable q_cv_;
    std::deque<Item> q_;
    size_t queued_video_ = 0;
    uint64_t dropped_ = 0;

    std::mutex pool_mu_;
    std::vector<std::pair<ID3D11Texture2D *, ID3D11Texture2D *>> pool_;
    int pool_w_ = 0, pool_h_ = 0, pool_out_ = 0;
    ID3D11DeviceContext *ctx_ = nullptr;

    mutable std::mutex info_mu_;
    StreamConfig cfg_;
    StreamStats stats_;
    int64_t start_us_ = 0;
    Out *out_ = nullptr;
};

} // namespace airscreen
