#include "device_manager.h"
#include "diagnostics.h"
#include "settings.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace airscreen {
namespace {

std::string normalize_id(const std::string &raw, const std::string &fallback_name) {
    if (!raw.empty()) {
        return raw;
    }
    if (!fallback_name.empty()) {
        return "name:" + fallback_name;
    }
    return "airplay:default";
}

} // namespace

DeviceManager::DeviceManager() = default;

std::string DeviceManager::default_trust_path() const {
    return app_data_dir_utf8() + "\\trusted_devices.ini";
}

void DeviceManager::set_policy(ConnectionPolicy policy) {
    std::lock_guard<std::mutex> lock(mu_);
    policy_ = policy;
}

ConnectionPolicy DeviceManager::policy() const {
    std::lock_guard<std::mutex> lock(mu_);
    return policy_;
}

void DeviceManager::set_strict_trust(bool strict) {
    std::lock_guard<std::mutex> lock(mu_);
    strict_trust_ = strict;
}

bool DeviceManager::strict_trust() const {
    std::lock_guard<std::mutex> lock(mu_);
    return strict_trust_;
}

void DeviceManager::load_trust_store(const std::string &path) {
    std::string file = path.empty() ? default_trust_path() : path;
    std::ifstream in(file);
    if (!in) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    trust_map_.clear();
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line[0] == '[') {
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string id = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        if (val == "trusted" || val == "1") {
            trust_map_[id] = DeviceTrust::Trusted;
        } else if (val == "blocked" || val == "2") {
            trust_map_[id] = DeviceTrust::Blocked;
        }
    }
}

bool DeviceManager::save_trust_store(const std::string &path) const {
    std::string file = path.empty() ? default_trust_path() : path;
    std::string tmp = file + ".tmp";
    {
        std::lock_guard<std::mutex> lock(mu_);
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) {
            return false;
        }
        out << "[TrustedDevices]\n";
        for (const auto &kv : trust_map_) {
            if (kv.second == DeviceTrust::Trusted) {
                out << kv.first << "=trusted\n";
            } else if (kv.second == DeviceTrust::Blocked) {
                out << kv.first << "=blocked\n";
            }
        }
        out.flush();
        if (!out) {
            return false;
        }
    }
    return MoveFileExA(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

void DeviceManager::set_trust(const std::string &device_id, DeviceTrust trust) {
    std::lock_guard<std::mutex> lock(mu_);
    if (trust == DeviceTrust::Default) {
        trust_map_.erase(device_id);
    } else {
        trust_map_[device_id] = trust;
    }
    auto it = sessions_.find(device_id);
    if (it != sessions_.end()) {
        it->second.trust = trust;
    }
}

DeviceTrust DeviceManager::trust_of(const std::string &device_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = trust_map_.find(device_id);
    return it == trust_map_.end() ? DeviceTrust::Default : it->second;
}

bool DeviceManager::authorize_device(const std::string &device_id, const std::string &model, const std::string &name) {
    std::string id = normalize_id(device_id, name);
    std::lock_guard<std::mutex> lock(mu_);
    DeviceTrust t = DeviceTrust::Default;
    auto it = trust_map_.find(id);
    if (it != trust_map_.end()) {
        t = it->second;
    }
    if (t == DeviceTrust::Blocked) {
        Diagnostics::instance().log(ErrorSeverity::Warning, "security",
                                    "Rejected blocked AirPlay device: " + id + " (" + name + ")",
                                    "A blocked device attempted to connect and was rejected.");
        auto &s = sessions_[id];
        s.id = id;
        s.name = name.empty() ? "Unknown device" : name;
        s.model = model;
        s.transport = TransportKind::AirPlay;
        s.state = SessionState::Blocked;
        s.trust = t;
        return false;
    }
    if (strict_trust_ && t != DeviceTrust::Trusted) {
        Diagnostics::instance().log(ErrorSeverity::Warning, "security",
                                    "Rejected untrusted AirPlay device under strict mode: " + id + " (" + name + ")",
                                    "Untrusted device rejected (strict trust mode is enabled).");
        return false;
    }
    // Duplicate active session guard: only reject a genuinely different device while an already-identified
    // real device is actively Streaming (never during initial handshake or against a placeholder id).
    if (!active_airplay_id_.empty() && active_airplay_id_ != "airplay:default" && active_airplay_id_ != id) {
        auto active_it = sessions_.find(active_airplay_id_);
        if (active_it != sessions_.end() && active_it->second.state == SessionState::Streaming) {
            Diagnostics::instance().log(ErrorSeverity::Warning, "devices",
                                        "Ignored concurrent AirPlay session from " + id + " while " +
                                            active_airplay_id_ + " is actively streaming");
            return false;
        }
    }
    return true;
}

void DeviceManager::on_airplay_connected(const std::string &device_id, const std::string &model, const std::string &name) {
    if (device_id.empty() && name.empty()) {
        // TCP accepted before RTSP SETUP sent deviceID/name: wait for real identity before tracking session.
        return;
    }
    std::string id = normalize_id(device_id, name);
    std::lock_guard<std::mutex> lock(mu_);
    sessions_.erase("airplay:default");
    auto &s = sessions_[id];
    s.id = id;
    if (!name.empty()) {
        s.name = name;
    } else if (s.name.empty()) {
        s.name = "AirPlay Device";
    }
    if (!model.empty()) {
        s.model = model;
    }
    s.transport = TransportKind::AirPlay;
    s.state = SessionState::Connected;
    auto tit = trust_map_.find(id);
    s.trust = tit == trust_map_.end() ? DeviceTrust::Default : tit->second;
    if (s.connected_tick_ms == 0) {
        s.connected_tick_ms = GetTickCount64();
    }
    s.last_error.clear();
    active_airplay_id_ = id;
}

void DeviceManager::on_airplay_streaming(const std::string &device_id, int w, int h, double fps, bool audio,
                                         ConnectionQuality q) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string id = !device_id.empty() ? device_id : active_airplay_id_;
    if (id.empty()) {
        id = "airplay:default";
        active_airplay_id_ = id;
    }
    auto &s = sessions_[id];
    s.id = id;
    s.transport = TransportKind::AirPlay;
    s.state = SessionState::Streaming;
    if (s.connected_tick_ms == 0) {
        s.connected_tick_ms = GetTickCount64();
    }
    if (w > 0 && h > 0) {
        s.video_width = w;
        s.video_height = h;
    }
    s.fps = fps;
    s.audio_active = audio;
    s.quality = q;
}

void DeviceManager::on_airplay_disconnected(const std::string &device_id) {
    std::lock_guard<std::mutex> lock(mu_);
    std::string id = !device_id.empty() ? device_id : active_airplay_id_;
    auto it = sessions_.find(id);
    if (it != sessions_.end()) {
        it->second.state = SessionState::Disconnected;
        it->second.connected_tick_ms = 0;
        it->second.fps = 0.0;
        it->second.audio_active = false;
        it->second.quality = ConnectionQuality::Offline;
    }
    if (id == active_airplay_id_) {
        active_airplay_id_.clear();
    }
}

void DeviceManager::update_usb_devices(const UsbDiagnostics &diag) {
    std::lock_guard<std::mutex> lock(mu_);
    usb_diag_ = diag;
    // Remove stale USB-only sessions no longer attached
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        if (it->second.transport == TransportKind::Usb) {
            bool still = std::any_of(diag.devices.begin(), diag.devices.end(), [&](const UsbDeviceInfo &u) {
                return ("usb:" + u.udid) == it->first;
            });
            if (!still) {
                it = sessions_.erase(it);
                continue;
            }
        }
        ++it;
    }
    for (const auto &u : diag.devices) {
        std::string key = "usb:" + u.udid;
        auto &s = sessions_[key];
        s.id = key;
        s.name = u.name;
        s.model = u.model;
        s.transport = TransportKind::Usb;
        s.state = SessionState::Discovered;
        s.last_error = u.video_cap == UsbVideoCapability::RequiresAmds
                           ? "Install Apple Devices or iTunes for USB pairing"
                           : "USB detected (use AirPlay over Wi-Fi for mirroring)";
    }
}

std::vector<DeviceSession> DeviceManager::list_devices() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<DeviceSession> out;
    out.reserve(sessions_.size());
    for (const auto &kv : sessions_) {
        out.push_back(kv.second);
    }
    std::sort(out.begin(), out.end(), [](const DeviceSession &a, const DeviceSession &b) {
        bool a_live = (a.state == SessionState::Streaming || a.state == SessionState::Connected);
        bool b_live = (b.state == SessionState::Streaming || b.state == SessionState::Connected);
        if (a_live != b_live) {
            return a_live > b_live;
        }
        return a.name < b.name;
    });
    return out;
}

bool DeviceManager::has_active_session() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (active_airplay_id_.empty()) {
        return false;
    }
    auto it = sessions_.find(active_airplay_id_);
    return it != sessions_.end() &&
           (it->second.state == SessionState::Connected || it->second.state == SessionState::Streaming);
}

DeviceSession DeviceManager::active_session() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!active_airplay_id_.empty()) {
        auto it = sessions_.find(active_airplay_id_);
        if (it != sessions_.end()) {
            return it->second;
        }
    }
    return {};
}

UsbDiagnostics DeviceManager::usb_diagnostics() const {
    std::lock_guard<std::mutex> lock(mu_);
    return usb_diag_;
}

const wchar_t *DeviceManager::transport_label(TransportKind t) {
    return t == TransportKind::Usb ? L"USB" : L"AirPlay (Wi-Fi)";
}

const wchar_t *DeviceManager::state_label(SessionState s) {
    switch (s) {
    case SessionState::Streaming:
        return L"Mirroring";
    case SessionState::Connected:
        return L"Connected";
    case SessionState::Pairing:
        return L"Pairing";
    case SessionState::Discovered:
        return L"Detected";
    case SessionState::Blocked:
        return L"Blocked";
    case SessionState::Error:
        return L"Error";
    default:
        return L"Disconnected";
    }
}

} // namespace airscreen
