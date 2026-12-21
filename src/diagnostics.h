#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace airscreen {

enum class ErrorSeverity {
    Info = 0,
    Recoverable = 1,
    Warning = 2,
    Critical = 3,
    Fatal = 4,
};

enum class PowerMode {
    Performance = 0,
    Balanced = 1,
    Efficiency = 2,
};

enum class QualityProfile {
    Performance = 0,    // Bilinear scaling, 1080p cap
    Balanced = 1,       // Mipmapped bilinear/bicubic, 1440p
    HighQuality = 2,    // Catmull-Rom bicubic + mips, 1440p/4K
    MaximumQuality = 3, // Catmull-Rom bicubic + 4K + HEVC
};

struct DiagnosticEntry {
    uint64_t seq = 0;
    uint64_t timestamp_ms = 0;
    ErrorSeverity severity = ErrorSeverity::Info;
    std::string component;
    std::string message;
    std::string user_message;
};

struct TelemetrySnapshot {
    // Video
    double decode_ms = 0.0;
    double render_ms = 0.0;
    double present_ms = 0.0;
    double incoming_fps = 0.0;
    double rendered_fps = 0.0;
    double video_bitrate_kbps = 0.0;
    uint64_t video_frames_decoded = 0;
    uint64_t video_frames_dropped = 0;
    uint32_t video_queue_depth = 0;
    int video_width = 0;
    int video_height = 0;
    bool hw_decode = false;
    std::string decoder_name;
    std::string color_space;
    std::string gpu_adapter;

    // Audio
    double audio_buffer_ms = 0.0;
    double audio_target_ms = 80.0;
    uint32_t audio_rebuffers = 0;
    uint32_t audio_dropped_ms = 0;
    int audio_out_rate = 0;
    std::string audio_device;

    // Recording
    bool rec_active = false;
    bool rec_paused = false;
    double rec_seconds = 0.0;
    double rec_bitrate_kbps = 0.0;
    uint64_t rec_bytes = 0;
    uint64_t rec_dropped = 0;
    std::string rec_encoder;

    // Streaming
    bool stream_active = false;
    double stream_bitrate_kbps = 0.0;
    uint64_t stream_dropped = 0;
    std::string stream_status;

    // Network
    double net_jitter_ms = 0.0;
    int net_quality = 0; // 0=Offline, 1=Poor, 2=Fair, 3=Good, 4=Excellent
    uint32_t net_stalls = 0;
};

// Centralized thread-safe logging, structured error reporting, and real measured telemetry.
class Diagnostics {
public:
    static Diagnostics &instance();

    void log(ErrorSeverity sev, const char *component, const std::string &msg,
             const std::string &user_msg = {});
    void log_raw(const char *msg, bool flush = false);
    void rotate_log_file();
    void close_log();

    std::vector<DiagnosticEntry> recent_entries(size_t max_count = 100) const;
    std::string last_user_error() const;
    void clear_user_error();

    // Video telemetry updates (called from decode / render threads)
    void record_video_decode(double decode_ms, int w, int h, bool hw, const char *decoder,
                             const char *color_space, uint32_t queue_depth);
    void record_video_render(double render_ms, double present_ms);
    void record_video_drop(uint64_t count = 1);
    void set_gpu_adapter(const std::string &name);
    void reset_video_stream();

    // Audio telemetry updates
    void record_audio_state(double buffer_ms, double target_ms, uint32_t rebuffers, uint32_t dropped_ms,
                            int out_rate, const std::string &device);

    // Network telemetry updates
    void record_network_state(double jitter_ms, double incoming_fps, double bitrate_kbps,
                              int quality, uint32_t stalls);

    // Recording & Streaming telemetry updates
    void record_recorder_state(bool active, bool paused, double seconds, double bitrate_kbps,
                               uint64_t bytes, uint64_t dropped, const std::string &encoder);
    void record_stream_state(bool active, double bitrate_kbps, uint64_t dropped, const std::string &status);

    TelemetrySnapshot snapshot() const;

    // Resource & Power Efficiency settings
    void set_power_mode(PowerMode mode) { power_mode_.store(mode); }
    PowerMode power_mode() const { return power_mode_.load(); }
    void set_quality_profile(QualityProfile profile) { quality_profile_.store(profile); }
    QualityProfile quality_profile() const { return quality_profile_.load(); }

    // Recommended idle timer interval (ms) and preview cap (us) based on power mode and window visibility.
    uint32_t idle_timer_ms(bool window_visible, bool window_foreground) const;
    int64_t preview_interval_us() const;

private:
    Diagnostics() = default;
    ~Diagnostics();

    mutable std::mutex log_mu_;
    std::deque<DiagnosticEntry> entries_;
    std::string last_user_error_;
    uint64_t next_seq_ = 1;
    void *log_stream_ = nullptr;

    mutable std::mutex tel_mu_;
    TelemetrySnapshot snap_;
    int64_t render_win_start_us_ = 0;
    uint32_t render_win_frames_ = 0;

    std::atomic<PowerMode> power_mode_{PowerMode::Balanced};
    std::atomic<QualityProfile> quality_profile_{QualityProfile::HighQuality};
};

const char *severity_name(ErrorSeverity s);

} // namespace airscreen
