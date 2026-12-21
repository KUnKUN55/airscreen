#pragma once

#include "usb_transport.h"
#include "network_monitor.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace airscreen {

enum class TransportKind {
    AirPlay = 0,
    Usb = 1,
};

enum class ConnectionPolicy {
    Auto = 0,
    UsbPreferred = 1,
    WirelessPreferred = 2,
};

enum class SessionState {
    Discovered = 0,
    Pairing = 1,
    Connected = 2,
    Streaming = 3,
    Disconnected = 4,
    Blocked = 5,
    Error = 6,
};

enum class DeviceTrust {
    Default = 0, // Allowed unless require_approval_ is enabled
    Trusted = 1,
    Blocked = 2,
};

struct DeviceSession {
    std::string id;         // Unique device identifier (AirPlay deviceid/MAC or USB UDID)
    std::string name;       // Friendly name (e.g., "iPhone 15 Pro")
    std::string model;      // Hardware model (e.g., "iPhone16,1")
    TransportKind transport = TransportKind::AirPlay;
    SessionState state = SessionState::Discovered;
    DeviceTrust trust = DeviceTrust::Default;
    uint64_t connected_tick_ms = 0;
    int video_width = 0;
    int video_height = 0;
    double fps = 0.0;
    bool audio_active = false;
    ConnectionQuality quality = ConnectionQuality::Offline;
    std::string last_error;
};

// Centralized Device & Session Manager across AirPlay and USB transports.
// Enforces session isolation, duplicate connection prevention, and device trust management.
class DeviceManager {
public:
    DeviceManager();

    void set_policy(ConnectionPolicy policy);
    ConnectionPolicy policy() const;

    // Trust management (persisted to %APPDATA%\AirScreen\trusted_devices.ini)
    void load_trust_store(const std::string &path = {});
    bool save_trust_store(const std::string &path = {}) const;
    void set_trust(const std::string &device_id, DeviceTrust trust);
    DeviceTrust trust_of(const std::string &device_id) const;
    // Returns false if the device is explicitly blocked (or when strict allowlist is enabled and device is untrusted).
    bool authorize_device(const std::string &device_id, const std::string &model, const std::string &name);
    void set_strict_trust(bool strict);
    bool strict_trust() const;

    // AirPlay session lifecycle (isolated by device_id)
    void on_airplay_connected(const std::string &device_id, const std::string &model, const std::string &name);
    void on_airplay_streaming(const std::string &device_id, int w, int h, double fps, bool audio, ConnectionQuality q);
    void on_airplay_disconnected(const std::string &device_id);

    // USB discovery sync
    void update_usb_devices(const UsbDiagnostics &diag);

    std::vector<DeviceSession> list_devices() const;
    bool has_active_session() const;
    DeviceSession active_session() const;
    UsbDiagnostics usb_diagnostics() const;

    static const wchar_t *transport_label(TransportKind t);
    static const wchar_t *state_label(SessionState s);

private:
    std::string default_trust_path() const;

    mutable std::mutex mu_;
    ConnectionPolicy policy_ = ConnectionPolicy::Auto;
    bool strict_trust_ = false;
    std::unordered_map<std::string, DeviceTrust> trust_map_;
    std::unordered_map<std::string, DeviceSession> sessions_;
    std::string active_airplay_id_;
    UsbDiagnostics usb_diag_;
};

} // namespace airscreen
