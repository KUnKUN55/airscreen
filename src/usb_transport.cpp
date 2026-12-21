#include "usb_transport.h"
#include "diagnostics.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <setupapi.h>
#include <devguid.h>
#include <plist/plist.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "setupapi.lib")

namespace airscreen {
namespace {

#pragma pack(push, 1)
struct UsbmuxHeader {
    uint32_t length;
    uint32_t version; // 1 = plist protocol
    uint32_t message; // 8 = plist message
    uint32_t tag;
};
#pragma pack(pop)

constexpr uint16_t kUsbmuxPort = 27015;

bool send_all(SOCKET s, const char *buf, int len) {
    int sent = 0;
    while (sent < len) {
        int n = send(s, buf + sent, len - sent, 0);
        if (n <= 0) {
            return false;
        }
        sent += n;
    }
    return true;
}

bool recv_all(SOCKET s, char *buf, int len) {
    int got = 0;
    while (got < len) {
        int n = recv(s, buf + got, len - got, 0);
        if (n <= 0) {
            return false;
        }
        got += n;
    }
    return true;
}

bool check_quicktime_libusb_dll() {
    // Check whether a QuickTime USB libusb filter DLL is present alongside AirScreen or in system PATH.
    HMODULE m1 = LoadLibraryExW(L"libusb-1.0.dll", nullptr, LOAD_LIBRARY_AS_DATAFILE);
    if (m1) {
        FreeLibrary(m1);
        return true;
    }
    HMODULE m2 = LoadLibraryExW(L"libusb0.dll", nullptr, LOAD_LIBRARY_AS_DATAFILE);
    if (m2) {
        FreeLibrary(m2);
        return true;
    }
    return false;
}

// Connects to Apple Mobile Device Service (usbmuxd) at 127.0.0.1:27015 and issues a plist ListDevices query.
bool query_usbmuxd(std::vector<UsbDeviceInfo> &out) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return false;
    }

    // Non-blocking connect with short 150ms timeout so probing never stalls the UI or background worker.
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kUsbmuxPort);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    int rc = connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr));
    if (rc == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) {
        closesocket(s);
        return false;
    }
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    timeval tv = {0, 150000};
    if (select(0, nullptr, &wfds, nullptr, &tv) <= 0) {
        closesocket(s);
        return false;
    }
    int so_err = 0;
    int so_len = sizeof(so_err);
    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&so_err), &so_len);
    if (so_err != 0) {
        closesocket(s);
        return false;
    }

    // Switch back to blocking with 400ms read/write timeouts.
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    DWORD timeout_ms = 400;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout_ms), sizeof(timeout_ms));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&timeout_ms), sizeof(timeout_ms));

    static const char kListDevicesXml[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
        "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n"
        "<dict>\n"
        "  <key>ClientVersionString</key><string>AirScreen</string>\n"
        "  <key>MessageType</key><string>ListDevices</string>\n"
        "  <key>ProgName</key><string>AirScreen</string>\n"
        "  <key>kLibUSBMuxVersion</key><integer>3</integer>\n"
        "</dict>\n"
        "</plist>\n";

    uint32_t body_len = (uint32_t) (sizeof(kListDevicesXml) - 1);
    UsbmuxHeader hdr;
    hdr.length = sizeof(UsbmuxHeader) + body_len;
    hdr.version = 1;
    hdr.message = 8;
    hdr.tag = 1;

    if (!send_all(s, reinterpret_cast<const char *>(&hdr), sizeof(hdr)) ||
        !send_all(s, kListDevicesXml, (int) body_len)) {
        closesocket(s);
        return false;
    }

    UsbmuxHeader resp_hdr = {};
    if (!recv_all(s, reinterpret_cast<char *>(&resp_hdr), sizeof(resp_hdr))) {
        closesocket(s);
        return false;
    }
    if (resp_hdr.length <= sizeof(UsbmuxHeader) || resp_hdr.length > 1024 * 1024) {
        closesocket(s);
        return true; // AMDS responded, empty or invalid payload
    }
    uint32_t payload_len = resp_hdr.length - sizeof(UsbmuxHeader);
    std::string payload(payload_len, '\0');
    if (!recv_all(s, payload.data(), (int) payload_len)) {
        closesocket(s);
        return true;
    }
    closesocket(s);

    plist_t root = nullptr;
    plist_from_memory(payload.data(), payload_len, &root, nullptr);
    if (!root || plist_get_node_type(root) != PLIST_DICT) {
        if (root) {
            plist_free(root);
        }
        return true;
    }
    plist_t dev_list = plist_dict_get_item(root, "DeviceList");
    if (dev_list && plist_get_node_type(dev_list) == PLIST_ARRAY) {
        uint32_t n = plist_array_get_size(dev_list);
        for (uint32_t i = 0; i < n; ++i) {
            plist_t item = plist_array_get_item(dev_list, i);
            if (!item || plist_get_node_type(item) != PLIST_DICT) {
                continue;
            }
            plist_t props = plist_dict_get_item(item, "Properties");
            if (!props || plist_get_node_type(props) != PLIST_DICT) {
                continue;
            }
            UsbDeviceInfo info;
            info.via_usbmuxd = true;
            plist_t p_id = plist_dict_get_item(props, "DeviceID");
            if (p_id && plist_get_node_type(p_id) == PLIST_UINT) {
                uint64_t v = 0;
                plist_get_uint_val(p_id, &v);
                info.device_id = (uint32_t) v;
            }
            plist_t p_pid = plist_dict_get_item(props, "ProductID");
            if (p_pid && plist_get_node_type(p_pid) == PLIST_UINT) {
                uint64_t v = 0;
                plist_get_uint_val(p_pid, &v);
                info.product_id = (uint16_t) v;
            }
            plist_t p_sn = plist_dict_get_item(props, "SerialNumber");
            if (p_sn && plist_get_node_type(p_sn) == PLIST_STRING) {
                char *sn = nullptr;
                plist_get_string_val(p_sn, &sn);
                if (sn) {
                    info.udid = sn;
                    free(sn);
                }
            }
            plist_t p_ct = plist_dict_get_item(props, "ConnectionType");
            std::string conn_type;
            if (p_ct && plist_get_node_type(p_ct) == PLIST_STRING) {
                char *ct = nullptr;
                plist_get_string_val(p_ct, &ct);
                if (ct) {
                    conn_type = ct;
                    free(ct);
                }
            }
            if (!conn_type.empty() && conn_type != "USB") {
                continue; // Only USB-attached devices here
            }
            char model_buf[64];
            snprintf(model_buf, sizeof(model_buf), "Apple iOS Device (USB PID 0x%04X)", info.product_id);
            info.model = model_buf;
            info.name = (info.product_id == 0x12AB || info.product_id == 0x129A || info.product_id == 0x129F)
                            ? "iPad (USB)"
                            : "iPhone / iPad (USB)";
            info.video_cap = UsbVideoCapability::RequiresQuickTimeDriver;
            out.push_back(std::move(info));
        }
    }
    plist_free(root);
    return true;
}

// Scans Windows SetupAPI USB enumerator for Apple devices (VID_05AC) even when AMDS is absent.
std::vector<UsbDeviceInfo> scan_apple_usb_pnp() {
    std::vector<UsbDeviceInfo> out;
    HDEVINFO devs = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (devs == INVALID_HANDLE_VALUE) {
        return out;
    }
    SP_DEVINFO_DATA data = {};
    data.cbSize = sizeof(data);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devs, i, &data); ++i) {
        wchar_t inst_id[512] = {};
        if (!SetupDiGetDeviceInstanceIdW(devs, &data, inst_id, 512, nullptr)) {
            continue;
        }
        std::wstring id_w(inst_id);
        std::wstring upper = id_w;
        std::transform(upper.begin(), upper.end(), upper.begin(), ::towupper);
        if (upper.find(L"VID_05AC") == std::wstring::npos) {
            continue;
        }
        // Only count parent composite / mobile device entries (skip duplicate MI_ sub-interfaces)
        if (upper.find(L"&MI_") != std::wstring::npos) {
            continue;
        }
        uint16_t pid = 0;
        size_t pid_pos = upper.find(L"PID_");
        if (pid_pos != std::wstring::npos && pid_pos + 8 <= upper.size()) {
            pid = (uint16_t) wcstoul(upper.substr(pid_pos + 4, 4).c_str(), nullptr, 16);
        }
        if (!UsbTransport::is_apple_ios_pid(pid)) {
            continue;
        }
        UsbDeviceInfo info;
        info.pnp_present = true;
        info.product_id = pid;
        size_t slash = id_w.find_last_of(L'\\');
        if (slash != std::wstring::npos && slash + 1 < id_w.size()) {
            std::wstring sn_w = id_w.substr(slash + 1);
            int n = WideCharToMultiByte(CP_UTF8, 0, sn_w.c_str(), (int) sn_w.size(), nullptr, 0, nullptr, nullptr);
            if (n > 0) {
                info.udid.resize((size_t) n);
                WideCharToMultiByte(CP_UTF8, 0, sn_w.c_str(), (int) sn_w.size(), info.udid.data(), n, nullptr, nullptr);
            }
        }
        char model_buf[64];
        snprintf(model_buf, sizeof(model_buf), "Apple iOS USB (PID 0x%04X)", pid);
        info.model = model_buf;
        info.name = (pid == 0x12AB || pid == 0x129A || pid == 0x129F) ? "iPad (USB)" : "iPhone / iPad (USB)";
        info.video_cap = UsbVideoCapability::RequiresAmds;
        out.push_back(std::move(info));
    }
    SetupDiDestroyDeviceInfoList(devs);
    return out;
}

} // namespace

bool UsbTransport::is_apple_ios_pid(uint16_t pid) {
    // Standard Apple iOS/iPadOS USB Product IDs (iPhone / iPad / iPod Touch normal & mux modes)
    return (pid >= 0x1290 && pid <= 0x12AF);
}

UsbDiagnostics UsbTransport::probe() {
    UsbDiagnostics d;
    d.quicktime_driver_present = check_quicktime_libusb_dll();

    std::vector<UsbDeviceInfo> mux_devs;
    d.amds_reachable = query_usbmuxd(mux_devs);
    std::vector<UsbDeviceInfo> pnp_devs = scan_apple_usb_pnp();
    d.apple_usb_present = !mux_devs.empty() || !pnp_devs.empty();

    // Merge usbmuxd + PnP entries by UDID (case-insensitive)
    d.devices = std::move(mux_devs);
    for (auto &p : pnp_devs) {
        auto it = std::find_if(d.devices.begin(), d.devices.end(), [&](const UsbDeviceInfo &existing) {
            return !existing.udid.empty() && _stricmp(existing.udid.c_str(), p.udid.c_str()) == 0;
        });
        if (it != d.devices.end()) {
            it->pnp_present = true;
        } else {
            p.video_cap = d.amds_reachable ? UsbVideoCapability::RequiresQuickTimeDriver : UsbVideoCapability::RequiresAmds;
            d.devices.push_back(std::move(p));
        }
    }

    if (d.devices.empty()) {
        if (d.amds_reachable) {
            d.summary = "USB ready (Apple Mobile Device Service detected; no iOS device plugged in)";
        } else {
            d.summary = "No Apple USB device connected (Apple Mobile Device Service not running)";
        }
        d.requirement_note =
            "USB discovery uses Apple Mobile Device Service (Apple Devices / iTunes). "
            "Direct QuickTime USB video streaming on Windows requires an external libusb filter driver; "
            "AirPlay over Wi-Fi is active and recommended for zero-driver mirroring.";
    } else if (!d.amds_reachable) {
        d.summary = "Apple USB device detected — install Apple Devices or iTunes for USB pairing";
        d.requirement_note =
            "Detected via Windows USB PnP, but usbmuxd (127.0.0.1:27015) is not running. "
            "Use AirPlay Screen Mirroring over Wi-Fi for immediate wireless display.";
    } else {
        d.summary = std::to_string(d.devices.size()) + " Apple USB device(s) detected via usbmuxd";
        d.requirement_note =
            "Device is paired/visible over USB. Raw QuickTime USB video capture (0xFF/0x2A) is experimental "
            "and requires a libusb filter driver; AirPlay wireless mirroring is ready for immediate use.";
    }
    return d;
}

UsbTransport::~UsbTransport() {
    stop();
}

void UsbTransport::start(ChangeFn on_change) {
    stop();
    {
        std::lock_guard<std::mutex> lock(mu_);
        on_change_ = std::move(on_change);
    }
    run_ = true;
    thread_ = std::thread([this] { watch_loop(); });
}

void UsbTransport::stop() {
    run_ = false;
    if (thread_.joinable()) {
        thread_.join();
    }
}

UsbDiagnostics UsbTransport::latest() const {
    std::lock_guard<std::mutex> lock(mu_);
    return latest_;
}

void UsbTransport::watch_loop() {
    std::string last_sig;
    while (run_) {
        UsbDiagnostics d = probe();
        std::string sig = std::to_string(d.amds_reachable) + "|" + std::to_string(d.devices.size());
        for (const auto &dev : d.devices) {
            sig += "|" + dev.udid + ":" + std::to_string(dev.product_id);
        }
        ChangeFn cb;
        bool changed = (sig != last_sig);
        {
            std::lock_guard<std::mutex> lock(mu_);
            latest_ = d;
            if (changed) {
                cb = on_change_;
            }
        }
        if (changed) {
            last_sig = sig;
            Diagnostics::instance().log(ErrorSeverity::Info, "usb", d.summary);
            if (cb) {
                cb(d);
            }
        }
        // Poll every 3 seconds in small sleep slices so stop() returns promptly.
        for (int i = 0; i < 30 && run_; ++i) {
            Sleep(100);
        }
    }
}

} // namespace airscreen
