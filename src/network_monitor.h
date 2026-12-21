#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace airscreen {

enum class NetworkMode {
    StableQuality = 0,   // Steady cushion for jitter-free playback
    AdaptiveQuality = 1, // Adjusts audio/video buffering dynamically from measured jitter
    LowLatency = 2,      // Minimum receiver buffering for interactive mirroring
};

enum class ConnectionQuality {
    Offline = 0,
    Poor = 1,
    Fair = 2,
    Good = 3,
    Excellent = 4,
};

struct NetworkInterface {
    std::string name;
    std::string ipv4;
    std::string mac;
    bool wireless = false;
    bool has_gateway = false;
    bool up = false;
};

struct NetworkStats {
    ConnectionQuality quality = ConnectionQuality::Offline;
    double jitter_ms = 0.0;
    double bitrate_kbps = 0.0;
    double incoming_fps = 0.0;
    uint32_t stall_count = 0;
    int recommended_audio_target_ms = 80;
    int recommended_audio_max_ms = 250;
    int64_t recommended_video_cushion_us = 60000;
};

// Monitors real incoming AirPlay stream cadence, jitter, bandwidth, and interruptions.
// Computes honest connection quality and adaptive receiver buffer depths (never fakes sender bitrate control).
class NetworkAdaptationManager {
public:
    void set_mode(NetworkMode mode);
    NetworkMode mode() const;

    void reset();
    // Called whenever a video packet arrives (size in bytes, local QPC us, optional sender timestamp us).
    void on_video_packet(size_t bytes, int64_t arrival_us, int64_t sender_us);
    // Called whenever an audio packet arrives.
    void on_audio_packet(size_t bytes, int64_t arrival_us);

    NetworkStats stats(int64_t now_us = 0) const;

    static const wchar_t *quality_label(ConnectionQuality q);
    static const wchar_t *mode_label(NetworkMode m);
    static std::vector<NetworkInterface> list_interfaces();

private:
    struct Sample {
        int64_t arrival_us = 0;
        size_t bytes = 0;
    };

    void update_recommendations_locked();

    mutable std::mutex mu_;
    NetworkMode mode_ = NetworkMode::AdaptiveQuality;
    std::deque<Sample> video_win_;
    std::deque<Sample> audio_win_;
    int64_t last_video_arrival_us_ = 0;
    int64_t last_video_sender_us_ = 0;
    double jitter_us_ = 0.0;
    uint32_t stalls_ = 0;
    int64_t last_stall_us_ = 0;

    int rec_audio_target_ms_ = 80;
    int rec_audio_max_ms_ = 250;
    int64_t rec_video_cushion_us_ = 60000;
};

} // namespace airscreen
