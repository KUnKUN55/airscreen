#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace airscreen {

// Captures Windows desktop audio through WASAPI Loopback (48 kHz stereo float).
// Automatically recovers when the Windows default playback device changes or resets.
class LoopbackCapture {
public:
    static constexpr int kRate = 48000;
    static constexpr int kChannels = 2;

    using Sink = std::function<void(const float *pcm, int frames, int64_t local_us)>;

    struct Device {
        std::wstring id;
        std::wstring name;
    };
    static std::vector<Device> list_render_devices();

    LoopbackCapture() = default;
    ~LoopbackCapture() { stop(); }

    // Empty device_id = Windows default playback endpoint.
    bool start(const std::wstring &device_id, Sink sink);
    void stop();
    bool running() const { return run_.load(); }
    std::string error() const;
    std::wstring device_name() const;

private:
    void loop(std::wstring device_id, void *ready_event, bool *ok);

    std::thread thread_;
    std::atomic<bool> run_{false};
    Sink sink_;
    std::string error_;
    std::wstring name_;
};

} // namespace airscreen
