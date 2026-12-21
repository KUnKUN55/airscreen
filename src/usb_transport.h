#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace airscreen {

enum class UsbVideoCapability {
    NotConnected = 0,
    RequiresAmds = 1,            // Apple USB device plugged in, but Apple Mobile Device Service (usbmuxd) is not running
    RequiresQuickTimeDriver = 2, // Device visible via usbmuxd; raw QuickTime USB video (0xFF/0x2A) needs a libusb filter driver
    Ready = 3,                   // Reserved for when QuickTime USB bulk transport is available
};

struct UsbDeviceInfo {
    uint32_t device_id = 0; // usbmuxd DeviceID (0 if detected only via Windows PnP)
    std::string udid;       // SerialNumber from usbmuxd or PnP instance suffix
    std::string name;       // Friendly device name ("iPhone", "iPad", or lockdown name)
    std::string model;      // Product description (e.g. "Apple iPhone/iPad (PID 0x12A8)")
    uint16_t product_id = 0;
    bool via_usbmuxd = false;
    bool pnp_present = false;
    UsbVideoCapability video_cap = UsbVideoCapability::NotConnected;
};

struct UsbDiagnostics {
    bool amds_reachable = false;
    bool apple_usb_present = false;
    bool quicktime_driver_present = false;
    std::vector<UsbDeviceInfo> devices;
    std::string summary;
    std::string requirement_note;
};

// Discovers Apple iOS/iPadOS devices over USB using:
// 1. Real usbmuxd plist protocol on 127.0.0.1:27015 (Apple Mobile Device Service / Apple Devices / iTunes)
// 2. Windows SetupAPI USB enumeration for Apple Vendor ID (0x05AC) as fallback diagnostics
//
// Important (evidence-based): Standard Windows Apple drivers expose usbmuxd/lockdown for discovery and pairing,
// while raw QuickTime USB screen mirroring (Apple USB interface 0xFF/0x2A) requires switching the USB configuration
// via a libusb/WinUSB filter driver (as used by iPhoneMirror). This class never fakes USB video transport: it
// reports exact readiness and seamlessly coordinates fallback to AirPlay.
class UsbTransport {
public:
    using ChangeFn = std::function<void(const UsbDiagnostics &)>;

    UsbTransport() = default;
    ~UsbTransport();

    void start(ChangeFn on_change);
    void stop();
    bool running() const { return run_.load(); }

    // Synchronous one-shot probe (safe to call from diagnostics/tests without starting the watcher thread).
    static UsbDiagnostics probe();
    static bool is_apple_ios_pid(uint16_t pid);

    UsbDiagnostics latest() const;

private:
    void watch_loop();

    mutable std::mutex mu_;
    UsbDiagnostics latest_;
    ChangeFn on_change_;
    std::atomic<bool> run_{false};
    std::thread thread_;
};

} // namespace airscreen
