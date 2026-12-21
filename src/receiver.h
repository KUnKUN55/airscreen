#pragma once

#include "settings.h"
#include "video.h"
#include "audio.h"
#include "audio_mixer.h"
#include "loopback.h"
#include "recorder.h"
#include "network_monitor.h"
#include "device_manager.h"
#include "usb_transport.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct HWND__;
typedef HWND__ *HWND;

namespace airscreen {

enum class UiEvent {
    Connected,
    Disconnected,
    Pin,
    Log,
    VideoSize,
    VideoReady,
    ClientName,
    RecordingStopped, // message: error text, empty when the clip closed cleanly
    ComputerReady,    // the computer screen's first picture arrived
    ComputerClosed,   // the shared window closed or the display went away
    UsbChanged,       // USB Apple device list changed
    DeviceBlocked,    // An unauthorized/blocked device was rejected
};

class Receiver {
public:
    using UiFn = std::function<void(UiEvent, const std::string &)>;

    Receiver();
    ~Receiver();

    bool start(HWND hwnd, const Settings &settings, UiFn ui);
    void stop();
    bool rename(const std::string &name);
    bool set_require_pin(bool on);
    void set_always_on_top_flag(bool on) { (void) on; }
    bool set_high_quality(bool on);
    void set_smooth(bool on);
    void set_network_mode(NetworkMode mode);
    void set_quality_profile(QualityProfile profile);
    void set_power_mode(PowerMode mode);
    void set_connection_policy(ConnectionPolicy policy);
    void set_strict_trust(bool strict);
    void set_audio_output_device(const std::wstring &device_id);
    bool set_desktop_audio(bool enabled);

    // Call every few seconds from the UI thread: if the AirPlay advertisement stopped (its socket failed, or the
    // PC got a new address) it is started again, so the iPhone keeps finding this PC. False while it is down.
    bool keep_advertising();

    VideoPipeline &video() { return video_; }
    AudioPipeline &audio() { return audio_; }
    AudioMixer &mixer() { return mixer_; }
    Recorder &recorder() { return recorder_; }
    NetworkAdaptationManager &network() { return network_; }
    DeviceManager &devices() { return devices_; }
    UsbTransport &usb() { return usb_; }
    unsigned short raop_port() const { return raop_port_; }
    bool desktop_audio_running() const { return loopback_.running(); }

    bool connected() const { return connected_; }
    std::string pin() const;
    std::string client_name() const;
    std::string receiver_name() const { return name_; }

    // callbacks (public so C thunks can reach them)
    void on_audio(void *ntp, void *data);
    void on_video(void *ntp, void *data);
    void on_conn_init();
    void on_conn_destroy();
    void on_reset(int reason);
    void on_pin(const char *pin);
    void on_format(unsigned char ct, unsigned short spf, bool using_screen);
    void on_size(float w, float h);
    void on_volume(float db);
    void on_flush_audio();
    void on_flush_video();
    bool on_client_request(const char *device_id, const char *model, const char *name);
    void on_log(int level, const char *msg);

private:
    bool start_dnssd();
    bool start_raop();
    void apply_features();
    void teardown_session();
    int display_width() const;
    int display_height() const;
    std::vector<char> hw_bytes_;
    std::atomic<int> open_conns_{0};

    HWND hwnd_ = nullptr;
    Settings settings_;
    UiFn ui_;
    std::string name_;
    std::string mac_;
    std::string keyfile_;
    std::string pin_;
    std::string client_;
    std::string client_id_;
    std::string client_model_;
    std::atomic<bool> connected_{false};
    unsigned char pin_pw_ = 0;

    void *dnssd_ = nullptr;
    void *raop_ = nullptr;
    unsigned short raop_port_ = 0;
    int adv_failures_ = 0; // restarts of the advertisement in a row that did not take

    NetworkAdaptationManager network_;
    DeviceManager devices_;
    UsbTransport usb_;
    AudioMixer mixer_;
    LoopbackCapture loopback_;

    Recorder recorder_; // declared before the pipelines so it outlives their worker threads
    VideoPipeline video_;
    AudioPipeline audio_;
    std::mutex pin_mu_;
    uint64_t clock_offset_ = 0;
    uint32_t net_tick_ = 0;
};

} // namespace airscreen
