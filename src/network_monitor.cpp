#include "network_monitor.h"
#include "diagnostics.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace airscreen {
namespace {

constexpr int64_t kWindowUs = 2000000; // 2 second sliding window

int64_t qpc_now_us() {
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

std::string wide_to_utf8(const wchar_t *w) {
    if (!w || !*w) {
        return {};
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) {
        return {};
    }
    std::string s((size_t) n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

} // namespace

void NetworkAdaptationManager::set_mode(NetworkMode mode) {
    std::lock_guard<std::mutex> lock(mu_);
    mode_ = mode;
    update_recommendations_locked();
}

NetworkMode NetworkAdaptationManager::mode() const {
    std::lock_guard<std::mutex> lock(mu_);
    return mode_;
}

void NetworkAdaptationManager::reset() {
    std::lock_guard<std::mutex> lock(mu_);
    video_win_.clear();
    audio_win_.clear();
    last_video_arrival_us_ = 0;
    last_video_sender_us_ = 0;
    jitter_us_ = 0.0;
    stalls_ = 0;
    last_stall_us_ = 0;
    update_recommendations_locked();
}

void NetworkAdaptationManager::on_video_packet(size_t bytes, int64_t arrival_us, int64_t sender_us) {
    if (arrival_us <= 0) {
        arrival_us = qpc_now_us();
    }
    std::lock_guard<std::mutex> lock(mu_);
    if (last_video_arrival_us_ > 0) {
        int64_t dt_arrival = arrival_us - last_video_arrival_us_;
        if (sender_us > 0 && last_video_sender_us_ > 0) {
            int64_t dt_sender = sender_us - last_video_sender_us_;
            // RFC 3550 inter-arrival jitter estimator (ignore idle screen pauses > 250ms)
            if (dt_sender > 0 && dt_sender < 250000 && dt_arrival >= 0 && dt_arrival < 500000) {
                double d = std::fabs((double) (dt_arrival - dt_sender));
                jitter_us_ += (d - jitter_us_) / 16.0;
            }
            if (dt_arrival > 350000 && dt_sender < 120000) {
                ++stalls_;
                last_stall_us_ = arrival_us;
            }
        } else if (dt_arrival > 0 && dt_arrival < 250000) {
            // Fallback arrival variance when sender timestamp is unavailable
            double expected = 16666.0;
            double d = std::fabs((double) dt_arrival - expected);
            jitter_us_ += (d - jitter_us_) / 32.0;
        }
    }
    last_video_arrival_us_ = arrival_us;
    if (sender_us > 0) {
        last_video_sender_us_ = sender_us;
    }

    video_win_.push_back({arrival_us, bytes});
    while (!video_win_.empty() && arrival_us - video_win_.front().arrival_us > kWindowUs) {
        video_win_.pop_front();
    }
    update_recommendations_locked();
}

void NetworkAdaptationManager::on_audio_packet(size_t bytes, int64_t arrival_us) {
    if (arrival_us <= 0) {
        arrival_us = qpc_now_us();
    }
    std::lock_guard<std::mutex> lock(mu_);
    audio_win_.push_back({arrival_us, bytes});
    while (!audio_win_.empty() && arrival_us - audio_win_.front().arrival_us > kWindowUs) {
        audio_win_.pop_front();
    }
}

void NetworkAdaptationManager::update_recommendations_locked() {
    double jitter_ms = jitter_us_ / 1000.0;
    switch (mode_) {
    case NetworkMode::LowLatency:
        rec_audio_target_ms_ = 40;
        rec_audio_max_ms_ = 120;
        rec_video_cushion_us_ = 0;
        break;
    case NetworkMode::StableQuality:
        rec_audio_target_ms_ = 100;
        rec_audio_max_ms_ = 300;
        rec_video_cushion_us_ = 75000;
        break;
    case NetworkMode::AdaptiveQuality:
    default: {
        // Scale buffer smoothly with 3x measured jitter, bounded to sane real-time ranges.
        int target = (int) std::round(45.0 + jitter_ms * 3.0);
        rec_audio_target_ms_ = std::clamp(target, 50, 180);
        rec_audio_max_ms_ = std::clamp(rec_audio_target_ms_ * 3, 180, 420);
        int64_t cushion = (int64_t) std::round(25000.0 + jitter_us_ * 2.5);
        rec_video_cushion_us_ = std::clamp<int64_t>(cushion, 25000, 110000);
        break;
    }
    }
}

NetworkStats NetworkAdaptationManager::stats(int64_t now_us) const {
    if (now_us <= 0) {
        now_us = qpc_now_us();
    }
    std::lock_guard<std::mutex> lock(mu_);
    NetworkStats s;
    s.jitter_ms = jitter_us_ / 1000.0;
    s.stall_count = stalls_;
    s.recommended_audio_target_ms = rec_audio_target_ms_;
    s.recommended_audio_max_ms = rec_audio_max_ms_;
    s.recommended_video_cushion_us = rec_video_cushion_us_;

    if (video_win_.empty() && audio_win_.empty()) {
        s.quality = ConnectionQuality::Offline;
        return s;
    }

    size_t total_bytes = 0;
    int vcount = 0;
    int64_t oldest = now_us;
    for (const auto &v : video_win_) {
        if (now_us - v.arrival_us <= kWindowUs) {
            total_bytes += v.bytes;
            ++vcount;
            oldest = (std::min)(oldest, v.arrival_us);
        }
    }
    for (const auto &a : audio_win_) {
        if (now_us - a.arrival_us <= kWindowUs) {
            total_bytes += a.bytes;
            oldest = (std::min)(oldest, a.arrival_us);
        }
    }
    double span_s = (std::max)(0.25, (double) (now_us - oldest) / 1e6);
    s.bitrate_kbps = ((double) total_bytes * 8.0 / 1000.0) / span_s;
    s.incoming_fps = (double) vcount / span_s;

    bool recent_stall = last_stall_us_ > 0 && (now_us - last_stall_us_) < 5000000;
    if (vcount == 0 && (now_us - last_video_arrival_us_) > 5000000) {
        // iOS stops sending video when static; if audio is flowing or recent frame exists, stay connected.
        if (audio_win_.empty()) {
            s.quality = last_video_arrival_us_ > 0 ? ConnectionQuality::Good : ConnectionQuality::Offline;
            return s;
        }
    }
    if (recent_stall || s.jitter_ms > 40.0) {
        s.quality = ConnectionQuality::Poor;
    } else if (s.jitter_ms > 20.0) {
        s.quality = ConnectionQuality::Fair;
    } else if (s.jitter_ms > 8.0) {
        s.quality = ConnectionQuality::Good;
    } else {
        s.quality = ConnectionQuality::Excellent;
    }
    return s;
}

const wchar_t *NetworkAdaptationManager::quality_label(ConnectionQuality q) {
    switch (q) {
    case ConnectionQuality::Excellent:
        return L"Excellent";
    case ConnectionQuality::Good:
        return L"Good";
    case ConnectionQuality::Fair:
        return L"Fair";
    case ConnectionQuality::Poor:
        return L"Poor";
    default:
        return L"Idle";
    }
}

const wchar_t *NetworkAdaptationManager::mode_label(NetworkMode m) {
    switch (m) {
    case NetworkMode::StableQuality:
        return L"Stable Quality";
    case NetworkMode::LowLatency:
        return L"Low Latency";
    default:
        return L"Adaptive Quality";
    }
}

std::vector<NetworkInterface> NetworkAdaptationManager::list_interfaces() {
    std::vector<NetworkInterface> out;
    ULONG size = 16 * 1024;
    std::vector<BYTE> buf(size);
    auto *list = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data());
    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size) == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        list = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data());
    }
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size) != NO_ERROR) {
        return out;
    }
    for (auto *a = list; a; a = a->Next) {
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
            continue;
        }
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211) {
            continue;
        }
        NetworkInterface iface;
        iface.name = wide_to_utf8(a->FriendlyName);
        iface.wireless = (a->IfType == IF_TYPE_IEEE80211);
        iface.has_gateway = (a->FirstGatewayAddress != nullptr);
        iface.up = (a->OperStatus == IfOperStatusUp);
        if (a->FirstUnicastAddress && a->FirstUnicastAddress->Address.lpSockaddr &&
            a->FirstUnicastAddress->Address.lpSockaddr->sa_family == AF_INET) {
            auto *sin = reinterpret_cast<sockaddr_in *>(a->FirstUnicastAddress->Address.lpSockaddr);
            char ip[32];
            const BYTE *b = reinterpret_cast<const BYTE *>(&sin->sin_addr);
            snprintf(ip, sizeof(ip), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
            iface.ipv4 = ip;
        }
        if (a->PhysicalAddressLength == 6) {
            char mac[24];
            snprintf(mac, sizeof(mac), "%02x:%02x:%02x:%02x:%02x:%02x",
                     a->PhysicalAddress[0], a->PhysicalAddress[1], a->PhysicalAddress[2],
                     a->PhysicalAddress[3], a->PhysicalAddress[4], a->PhysicalAddress[5]);
            iface.mac = mac;
        }
        if (!iface.ipv4.empty()) {
            out.push_back(std::move(iface));
        }
    }
    return out;
}

} // namespace airscreen
