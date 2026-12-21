#pragma once

#include "audio_mixer.h"
#include "device_manager.h"
#include "diagnostics.h"
#include "network_monitor.h"
#include "streamer.h"
#include "usb_transport.h"

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace airscreen {

enum class NavTab {
    Home = 0,
    Devices = 1,
    Studio = 2,
    Recording = 3,
    Streaming = 4,
    Audio = 5,
    Privacy = 6,
    Settings = 7,
    Count = 8,
};

enum class UiHit {
    None = 0,
    NavTab,        // param = NavTab index
    Rename,
    OpenStudio,
    ShareComputer,
    StopComputer,
    ToggleRecord,
    PauseRecord,
    OpenRecFolder,
    ChooseRecFolder,
    ToggleStream,
    EditStreamUrl,
    EditStreamKey,
    StreamBitrate, // param = kbps
    ToggleFullscreen,
    ToggleTopmost,
    TogglePin,
    ToggleStrictTrust,
    ToggleLaser,
    ToggleAnnotate,
    ToggleMagnifier,
    ToggleSpotlight,
    OpenPanel,
    OpenEditor,
    OpenPreview,
    SelectScene,      // param = scene index
    SelectTransition, // param = TransitionKind
    SelectCanvas,     // param = 1080 / 1440 / 2160
    RecFormat,        // param = 0 MP4 / 1 MKV
    RecCodec,         // param = 0 H264 / 1 HEVC
    RecQuality,       // param = 0..3
    MixerMute,        // param = MixerChannelId
    MixerSolo,        // param = MixerChannelId
    MixerVolDown,     // param = MixerChannelId
    MixerVolUp,       // param = MixerChannelId
    MixerGate,        // param = MixerChannelId
    MixerComp,        // param = MixerChannelId
    MixerLimiter,     // param = MixerChannelId
    ToggleMic,
    ToggleDesktopAudio,
    StopAllCaptures,
    OpenLog,
    OpenProfiles,
    ThemeMode,        // param = 0 Light, 1 Dark, 2 System
    QualityProfile,   // param = 0..3
    NetworkMode,      // param = 0..2
    PowerMode,        // param = 0..2
    UpdateChannel,    // param = 0 Stable, 1 Preview
    UpdatePolicy,     // param = 0..3
    CheckUpdates,
    InstallUpdate,
    FirewallRule,
    RefreshUsb,
    Minimize,
    CloseApp,
};

struct HitResult {
    UiHit kind = UiHit::None;
    int param = 0;
    bool operator==(const HitResult &o) const { return kind == o.kind && param == o.param; }
    bool operator!=(const HitResult &o) const { return !(*this == o); }
};

struct UiSceneItem {
    std::wstring name;
    bool live = false;
};

struct UiView {
    NavTab tab = NavTab::Home;
    std::wstring name;
    std::wstring status;
    std::wstring pin;
    std::wstring network_hint;
    std::wstring detail;
    std::wstring update;
    bool connected = false;
    bool computer_live = false;
    std::wstring computer_name;
    bool recording = false;
    bool rec_paused = false;
    double rec_seconds = 0.0;
    bool streaming = false;
    bool always_on_top = false;
    bool require_pin = false;
    bool strict_trust = false;
    bool fullscreen = false;
    bool dark = false;
    int theme_mode = 2; // 0 Light, 1 Dark, 2 System
    bool laser = false;
    bool annotate = false;
    bool magnifier = false;
    bool spotlight = false;
    bool mic_on = false;
    bool desktop_audio_on = false;
    bool failed = false;
    unsigned short raop_port = 7000;

    // Studio & Recording config summary
    std::vector<UiSceneItem> scenes;
    int transition_kind = 1;
    int canvas_h = 1440;
    int rec_format = 0;
    int rec_codec = 0;
    int rec_quality = 2;
    std::wstring rec_dir;
    std::wstring disk_space_text;

    // Streaming config & status
    std::wstring stream_url_redacted;
    int stream_bitrate_kbps = 6000;
    StreamStats stream_stats;
    IntegrationStatus integrations;

    // Live diagnostics, devices, USB, and audio mixer
    TelemetrySnapshot telemetry;
    std::vector<DeviceSession> devices;
    UsbDiagnostics usb;
    ChannelConfig mixer_cfg[3];
    ChannelMeter mixer_meter[3];

    // Settings
    int quality_profile = 2;
    int network_mode = 1;
    int power_mode = 1;
    int update_channel = 0;
    int update_policy = 1;
    std::wstring app_data_path;
};

class ShellUi {
public:
    void startup();
    void shutdown();

    HICON icon32() const { return icon32_; }
    HICON icon16() const { return icon16_; }

    void paint(HWND hwnd, HDC hdc, RECT client, const UiView &view, HitResult hover);
    HitResult hit_test(POINT pt) const;
    bool cursor_hand(HitResult hit) const { return hit.kind != UiHit::None; }

    // Minimalist UI only animates live meters/status when active; zero idle animation burn.
    bool animating() const { return false; }
    RECT anim_rect(int) const { return RECT{0, 0, 0, 0}; }

private:
    struct HitArea {
        RECT rc{};
        UiHit kind = UiHit::None;
        int param = 0;
    };

    void ensure_icons();
    void destroy_icons();
    void drop_cache();
    bool ensure_cache(HDC hdc, int w, int h);
    void add_hit(float x, float y, float w, float h, UiHit kind, int param = 0);

    HICON icon32_ = nullptr;
    HICON icon16_ = nullptr;
    int dpi_ = 96;

    HDC cache_dc_ = nullptr;
    HBITMAP cache_bmp_ = nullptr;
    HGDIOBJ cache_old_ = nullptr;
    void *cache_bits_ = nullptr;
    int cache_w_ = 0, cache_h_ = 0;

    std::vector<HitArea> hits_;
};

ULONG_PTR gdiplus_startup();
void gdiplus_shutdown(ULONG_PTR token);

} // namespace airscreen
