#include <winsock2.h> // before anything pulls in windows.h, for the adapter lookup below
#include "receiver.h"
#include "settings.h"
#include "ui.h"
#include "control.h"
#include "editor.h"
#include "teach.h"
#include "laser.h"
#include "update.h"
#include "classroom.h"
#include "pointer_tools.h"
#include "streamer.h"
#include "annotation.h"
#include "diagnostics.h"
#include "app/resource.h"
#include "raop.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <iphlpapi.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <dbghelp.h>
#include <timeapi.h>
#include <algorithm>
#include <string>
#include <vector>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <memory>
#include <thread>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "dbghelp.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "comdlg32.lib")

namespace {

constexpr UINT WM_AIR_EVENT = WM_APP + 1;
constexpr UINT WM_TRAY = WM_APP + 2;
constexpr UINT WM_AIR_UPDATE = WM_APP + 3; // lParam: a new std::wstring, the version, a newline, the release page
constexpr UINT IDM_UPDATE_GET = 40080;
constexpr UINT IDM_UPDATE_AUTO = 40081;
constexpr UINT IDM_TITLE_BAR = 40082;
constexpr UINT IDM_MINIMIZE = 40083;
constexpr UINT IDM_STUDIO_OPEN = 40084;
constexpr UINT IDM_STUDIO_CLOSE = 40085;
constexpr UINT IDM_REC_ASK = 40086;
constexpr UINT IDM_REC_DIR = 40087;
constexpr UINT IDM_DASHBOARD = 40088;
constexpr UINT kTimerDash = 11; // live telemetry & audio meter refresh for the separate Dashboard window
constexpr UINT WM_AIR_RECOVERED = WM_APP + 4; // lParam: a new std::vector<std::wstring>, clips saved after a crash
constexpr UINT WM_AIR_DOWNLOAD = WM_APP + 5;  // update download progress, to the update dialog
constexpr UINT kTrayId = 1;
constexpr UINT kTimerDisconnect = 2;
constexpr UINT kTimerDrift = 3;
constexpr UINT kTimerRec = 4;
constexpr UINT kTimerPin = 5;
constexpr UINT kTimerSave = 6;
constexpr UINT kTimerAdvertise = 7; // checks that the iPhone can still find this PC
constexpr UINT kAdvertiseMs = 5000;
constexpr UINT kTimerUpdate = 8;
constexpr UINT kUpdateFirstMs = 15000;           // after start, once the receiver is settled
constexpr UINT kUpdateEveryMs = 12 * 3600 * 1000; // then twice a day, for a PC that is never restarted
constexpr UINT kTimerClass = 9;  // the countdown on screen, while one runs
constexpr UINT kTimerFade = 10;  // background music fading out
constexpr UINT kPinMs = 90000; // a PIN nobody typed in this long is stale
constexpr UINT kDisconnectMs = 400;
constexpr UINT kSaveMs = 800; // edits are saved this long after the last one
UINT g_taskbar_created = 0;

struct NameDlgState {
    std::wstring initial;
    std::wstring result;
    bool ok = false;
};

struct App : airscreen::TeachHost {
    HWND hwnd = nullptr;
    HWND video_hwnd = nullptr;
    HWND dash_hwnd = nullptr;
    HINSTANCE inst = nullptr;
    NOTIFYICONDATAW nid = {};
    airscreen::Settings settings_;
    airscreen::Receiver receiver;
    airscreen::ShellUi shell;
    airscreen::ShellUi dash_shell;
    airscreen::HitResult dash_hover{};
    bool fullscreen = false;
    bool running = true;
    bool mirroring = false; // the iPad's picture is showing
    bool start_failed = false;
    std::wstring update_version; // a newer release ("2.0.1"), once the update check found one
    std::wstring update_url;     // its release page
    std::wstring update_notes;
    bool balloon_update = false; // the last notification shown is the update one (a click opens its page)
    airscreen::NavTab active_tab = airscreen::NavTab::Home;
    airscreen::HitResult hover{};
    airscreen::Streamer streamer;
    airscreen::AnnotationOverlay annotation;
    airscreen::IntegrationStatus integrations;
    bool streaming = false;
    LONG windowed_style = 0;
    LONG windowed_ex = 0;
    RECT windowed_rc = {};
    std::wstring overlay_status = L"Ready to connect";
    std::wstring overlay_pin;
    std::wstring overlay_detail;
    bool connected = false;
    bool recording = false;
    std::vector<airscreen::MicCapture::Device> mics; // as listed when the menu last opened
    HICON icon = nullptr;
    HICON icon_sm = nullptr;

    // Teaching studio.
    airscreen::Profile profile_;
    int live_ = 0;               // index of the scene on air
    airscreen::Scene live_scene_; // its working copy: quick actions change this, not the saved scene
    airscreen::ControlPanel panel;
    airscreen::SceneEditor editor;
    airscreen::LaserPointer laser;
    std::wstring computer_name;
    std::wstring message; // last problem worth showing on the control panel
    std::vector<airscreen::Hotkey> hotkeys;
    std::wstring hotkey_problems_;
    int registered_hotkeys = 0;
    bool save_pending = false;

    // Classroom tools.
    airscreen::Magnifier magnifier;
    airscreen::Spotlight spotlight;
    airscreen::BackgroundMusic music;
    struct Countdown {
        bool on = false;
        bool waiting = false;    // the waiting room's countdown to the start of class
        ULONGLONG end = 0;       // GetTickCount64() when it reaches zero
        ULONGLONG done_until = 0; // "time's up" shows until then; 0 = still counting
        std::wstring label;
        int pos = 0;
        bool sound = true;
        std::wstring shown; // the text on air now, so it's only redrawn when it changes
    } timer;
    bool wait_builtin = false; // the waiting room shows its own title card, not a profile scene
    int wait_return = 0;       // the scene to go back to when the waiting room ends
    bool wait_switching = false;
    uint64_t rec_ticks = 0;    // recording timer ticks, for the disk check every few seconds
    bool disk_warned = false;

    // Required updates.
    std::string required_version; // a newer release this one must update to
    bool update_pending = false;  // found while on air: shown once nothing is
    bool update_dialog_open = false;

    void post_ui(airscreen::UiEvent ev, const std::string &msg) {
        auto *s = new std::string(msg);
        PostMessageW(hwnd, WM_AIR_EVENT, (WPARAM) ev, (LPARAM) s);
    }

    std::wstring utf16(const std::string &s) {
        if (s.empty()) {
            return {};
        }
        int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int) s.size(), nullptr, 0);
        std::wstring w(n, 0);
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int) s.size(), w.data(), n);
        return w;
    }

    std::string utf8(const std::wstring &w) {
        if (w.empty()) {
            return {};
        }
        int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int) w.size(), nullptr, 0, nullptr, nullptr);
        std::string s(n, 0);
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int) w.size(), s.data(), n, nullptr, nullptr);
        return s;
    }

    // Something is on air: the iPad's picture, the computer screen's, or both.
    bool studio_open = false; // the studio picture is up with nothing shared (Home → Studio)
    bool live() { return mirroring || receiver.video().computer_live() || studio_open; }
    HWND dialog_owner() {
        if (editor.is_open() && GetForegroundWindow() == editor.hwnd()) {
            return editor.hwnd();
        }
        return panel.visible() ? panel.hwnd() : hwnd;
    }

    // TeachHost
    airscreen::Profile &profile() override { return profile_; }
    airscreen::Settings &settings() override { return settings_; }
    airscreen::VideoPipeline &video() override { return receiver.video(); }
    void save_settings() override { airscreen::save_settings(settings_); }
    int live_index() override { return live_; }
    const airscreen::Scene &live_scene() override { return live_scene_; }
    void go_live(int index) override;
    void scene_changed(int index, bool to_air) override;
    void scenes_changed() override;
    void run(airscreen::Action a) override;
    void set_live_text(uint32_t layer_id, const std::wstring &text, bool show, bool keep) override;
    airscreen::TeachStatus status() override;
    void choose_computer() override;
    void stop_computer() override;
    void open_editor(bool preview_only) override { editor.open(inst, this, preview_only); }
    void open_dashboard() override;
    void open_settings() override { airscreen::teach_settings(dialog_owner(), this); }
    void switch_profile(const std::wstring &name) override;
    void layout(airscreen::DualLayout l) override;
    void keep_live_changes() override;
    void prefs_changed() override;
    std::wstring hotkey_problems() override { return hotkey_problems_; }
    HWND main_window() override { return hwnd; }
    HMENU app_menu() override;
    void set_zoom_hold(bool armed) override;
    void add_countdown_time(int seconds) override;
};

App *g_app = nullptr;

UINT window_dpi(HWND hwnd) {
    UINT dpi = GetDpiForWindow(hwnd);
    return dpi ? dpi : 96;
}

// The Windows title bar, when shown, matches the home screen: white paper, or navy in dark mode.
void set_dark_title(HWND hwnd) {
    BOOL dark = g_app && g_app->settings_.effective_dark_mode();
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    COLORREF caption = dark ? RGB(14, 17, 23) : RGB(248, 249, 251);
    COLORREF text = dark ? RGB(241, 245, 249) : RGB(15, 23, 42);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &text, sizeof(text));
}

void update_title(App *app);

void apply_record_config(App *app) {
    airscreen::RecordConfig cfg;
    cfg.container = app->settings_.rec_format == 1 ? airscreen::RecordConfig::Mkv : airscreen::RecordConfig::Mp4;
    cfg.video_codec = app->settings_.rec_codec == 1 ? airscreen::RecordConfig::Hevc : airscreen::RecordConfig::H264;
    cfg.audio_codec =
        app->settings_.rec_audio_codec == 1 ? airscreen::RecordConfig::Pcm : airscreen::RecordConfig::Aac;
    cfg.quality = (airscreen::RecordConfig::QualityPreset) std::clamp(app->settings_.rec_quality, 0, 4);
    cfg.custom_bitrate_kbps = app->settings_.rec_bitrate_kbps;
    cfg.fps = app->settings_.rec_fps <= 30 ? 30 : 60;
    cfg.preferred_encoder = app->settings_.rec_encoder;
    app->receiver.recorder().set_config(cfg);
}

void toggle_streaming(App *app) {
    if (app->streaming) {
        app->receiver.video().set_canvas_sink(nullptr);
        app->streamer.stop();
        app->streaming = false;
        update_title(app);
        InvalidateRect(app->hwnd, nullptr, FALSE);
        return;
    }
    std::string err;
    if (!airscreen::Streamer::validate_url(app->settings_.stream_url, &err)) {
        MessageBoxW(app->dialog_owner(),
                    (L"Cannot start stream: " + app->utf16(err) + L"\n\nSet a valid rtmp://, rtmps://, or srt:// URL in the Streaming tab.")
                        .c_str(),
                    L"AirScreen Streaming", MB_OK | MB_ICONINFORMATION);
        return;
    }
    airscreen::StreamConfig cfg;
    cfg.url = app->settings_.stream_url;
    cfg.stream_key = app->settings_.stream_key;
    cfg.video_bitrate_kbps = app->settings_.stream_bitrate_kbps;
    cfg.audio_bitrate_kbps = app->settings_.stream_audio_kbps;
    cfg.keyint_sec = app->settings_.stream_keyint_sec;
    cfg.fps = 60;
    if (!app->streamer.start(cfg)) {
        MessageBoxW(app->dialog_owner(), (L"Stream failed: " + app->utf16(app->streamer.stats().last_error)).c_str(),
                    L"AirScreen Streaming", MB_OK | MB_ICONWARNING);
        return;
    }
    app->streaming = true;
    app->receiver.video().set_canvas_sink([app](ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *y,
                                                ID3D11Texture2D *uv, int w, int h, int64_t ts) {
        app->streamer.on_canvas(dev, ctx, y, uv, w, h, ts);
    });
    if (!app->live()) {
        app->receiver.video().set_studio_open(true);
        app->studio_open = true;
    }
    app->receiver.video().request_render();
    update_title(app);
    InvalidateRect(app->hwnd, nullptr, FALSE);
}

// Without the title bar (the default), the window is only its picture: sharing it in Zoom, Teams or Meet shows
// no caption strip. It is moved by dragging any empty part, sized from its edges, and full screen and the menu
// are a double-click and a right-click away. Full screen has no frame anyway.
bool frameless(const App *app) {
    return app && !app->fullscreen && !app->settings_.title_bar;
}

void apply_title_bar(App *app) {
    SetWindowPos(app->hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void apply_topmost(HWND hwnd, bool on) {
    SetWindowPos(hwnd, on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// Keeps the PC and its display awake while anything is on air or recording: the iPad, the computer screen, the
// studio on its own, or a clip of any of them. Owned here, on the UI thread that lives as long as the app, so it
// never lapses with a worker thread; a teacher talking for an hour without touching the mouse is the normal case.
void update_keep_awake(App *app) {
    static int state = -1;
    bool need = app->live() || app->recording || app->receiver.video().computer_running() || app->timer.on;
    if ((int) need == state) {
        return;
    }
    state = need;
    SetThreadExecutionState(need ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED) : ES_CONTINUOUS);
    airscreen::append_log(need ? "keeping the PC awake (on air or recording)" : "PC may sleep again");
}

void update_title(App *app) {
    update_keep_awake(app);
    std::wstring t;
    if (app->recording) {
        auto &rec = app->receiver.recorder();
        int s = (int) rec.seconds();
        wchar_t r[64];
        swprintf_s(r, L"%s %02d:%02d:%02d%s - ", rec.paused() ? L"❚❚ PAUSED" : L"● REC", s / 3600, s / 60 % 60, s % 60,
                   rec.mic_running() ? L" + MIC" : L"");
        t = r;
    }
    t += L"AirScreen - " + app->utf16(app->settings_.name);
    if (app->live() && app->receiver.video().frozen()) {
        t += L" - Frozen";
    } else if (app->live()) {
        t += L" - Live";
    } else if (app->connected) {
        t += L" - Connected";
    } else {
        t += L" - Waiting";
    }
    SetWindowTextW(app->hwnd, t.c_str());
}

std::wstring recordings_dir(App *app) {
    return airscreen::recordings_folder(app->settings_);
}

void tray_balloon(App *app, const std::wstring &title, const std::wstring &text) {
    app->balloon_update = false;
    NOTIFYICONDATAW n = app->nid;
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(n.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(n.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

// Called when a clip ends for any reason: the user stopped it, mirroring ended, or the writer failed.
void finish_recording(App *app, const std::string &error) {
    if (!app->recording) {
        return;
    }
    app->recording = false;
    KillTimer(app->hwnd, kTimerRec);
    update_title(app);
    app->panel.refresh();
    std::wstring path = app->receiver.recorder().path();
    if (!error.empty()) {
        MessageBoxW(app->dialog_owner(), (L"Recording stopped: " + app->utf16(error)).c_str(), L"AirScreen",
                    MB_OK | MB_ICONWARNING);
    } else {
        size_t slash = path.find_last_of(L'\\');
        tray_balloon(app, L"Clip saved", slash == std::wstring::npos ? path : path.substr(slash + 1));
    }
}

void toggle_recording(App *app) {
    auto &rec = app->receiver.recorder();
    if (app->recording) {
        rec.stop();
        finish_recording(app, rec.last_error());
        return;
    }
    // The clip's name and folder first (with the free space), so nothing needs renaming afterwards.
    std::wstring path;
    const int canvas_h = app->settings_.canvas_h;
    if (app->settings_.rec_ask) {
        if (!airscreen::ask_recording(app->dialog_owner(), app->settings_, app->profile_.name, canvas_h, path)) {
            return;
        }
        airscreen::save_settings(app->settings_);
    } else {
        std::wstring dir = recordings_dir(app);
        path = airscreen::unique_clip_path(
            dir, airscreen::safe_file_name(airscreen::clip_name(app->profile_.name, app->utf16(app->settings_.rec_topic))));
        uint64_t free = airscreen::free_bytes(dir), per_hour = airscreen::Recorder::bytes_per_hour(canvas_h);
        if (free && free < per_hour) {
            std::wstring q = L"Only " + airscreen::format_bytes(free) + L" is free where clips are saved: enough for " +
                             airscreen::format_duration(free, per_hour) + L" of recording.\n\nRecord anyway?";
            if (MessageBoxW(app->dialog_owner(), q.c_str(), L"AirScreen", MB_YESNO | MB_ICONWARNING) != IDYES) {
                return;
            }
        }
    }
    if (!app->live() && !app->receiver.video().computer_running()) {
        // Nothing on air: record this PC on its own. Choose a display or window (the last one is offered first),
        // put it on air, and the clip starts with its first picture.
        app->run(airscreen::Action::ShowComputer);
        if (!app->receiver.video().computer_running()) {
            return; // the choice was cancelled
        }
    }
    apply_record_config(app);
    rec.start(path);
    app->receiver.video().request_render(); // first frame now, even if the screen is still
    app->recording = true;
    app->rec_ticks = 0;
    app->disk_warned = false;
    SetTimer(app->hwnd, kTimerRec, 500, nullptr);
    update_title(app);
    if (!rec.mic_error().empty()) {
        tray_balloon(app, L"Recording without the microphone", app->utf16(rec.mic_error()));
    }
    if (app->settings_.panel_auto & 2) {
        app->panel.show(false);
    }
    app->panel.refresh();
}

void toggle_pause(App *app) {
    if (!app->recording) {
        return;
    }
    auto &rec = app->receiver.recorder();
    rec.set_paused(!rec.paused());
    update_title(app);
    app->panel.refresh();
}

constexpr int kMicGains[] = {50, 100, 150, 200, 300};

// Pushes the mic settings to the recorder; mid-clip that switches the mic on, off or to another device.
void apply_mic(App *app) {
    auto &rec = app->receiver.recorder();
    bool ok = rec.set_mic(app->settings_.mic_enabled, app->utf16(app->settings_.mic_device),
                          app->settings_.mic_gain_pct / 100.0f);
    if (app->recording) {
        if (!ok) {
            tray_balloon(app, L"Microphone unavailable", app->utf16(rec.mic_error()));
        }
        update_title(app);
    }
}

void toggle_mic(App *app) {
    app->settings_.mic_enabled = !app->settings_.mic_enabled;
    airscreen::save_settings(app->settings_);
    apply_mic(app);
    if (app->recording && app->receiver.recorder().mic_error().empty()) {
        tray_balloon(app, app->settings_.mic_enabled ? L"Microphone on" : L"Microphone off",
                     L"Ctrl+M switches it during a recording");
    }
}

HMENU build_mic_menu(App *app) {
    app->mics = airscreen::MicCapture::list_devices();
    HMENU m = CreatePopupMenu();
    const auto &s = app->settings_;
    AppendMenuW(m, MF_STRING | (!s.mic_enabled ? MF_CHECKED : 0), IDM_MIC_OFF, L"Off");
    AppendMenuW(m, MF_STRING | (s.mic_enabled && s.mic_device.empty() ? MF_CHECKED : 0), IDM_MIC_DEFAULT,
                L"Windows default microphone");
    for (size_t i = 0; i < app->mics.size() && i < 99; ++i) {
        bool on = s.mic_enabled && app->utf16(s.mic_device) == app->mics[i].id;
        AppendMenuW(m, MF_STRING | (on ? MF_CHECKED : 0), IDM_MIC_DEV_BASE + (UINT) i, app->mics[i].name.c_str());
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < sizeof(kMicGains) / sizeof(kMicGains[0]); ++i) {
        wchar_t label[32];
        swprintf_s(label, L"Mic volume %d%%", kMicGains[i]);
        AppendMenuW(m, MF_STRING | (s.mic_gain_pct == kMicGains[i] ? MF_CHECKED : 0), IDM_MIC_GAIN_BASE + (UINT) i,
                    label);
    }
    return m;
}

void apply_video_fill(App *app) {
    app->receiver.video().set_cover(app->fullscreen && app->settings_.fill_screen);
}

void layout_chrome(App *app) {
    if (!app->hwnd) {
        return;
    }
    RECT rc = {};
    GetClientRect(app->hwnd, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (app->video_hwnd) {
        SetWindowPos(app->video_hwnd, HWND_BOTTOM, 0, 0, cw, ch,
                     SWP_NOACTIVATE);
    }
}

void set_fullscreen(App *app, bool on) {
    if (!app->hwnd || app->fullscreen == on) {
        if (on) {
            apply_video_fill(app);
        }
        return;
    }
    if (on) {
        app->windowed_style = GetWindowLongW(app->hwnd, GWL_STYLE);
        app->windowed_ex = GetWindowLongW(app->hwnd, GWL_EXSTYLE);
        GetWindowRect(app->hwnd, &app->windowed_rc);
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(app->hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetWindowLongW(app->hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowLongW(app->hwnd, GWL_EXSTYLE, WS_EX_APPWINDOW | WS_EX_TOPMOST);
        SetWindowPos(app->hwnd, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        app->fullscreen = true;
    } else {
        app->fullscreen = false; // first: the frame change below asks frameless() what to draw
        SetWindowLongW(app->hwnd, GWL_STYLE, app->windowed_style | WS_CLIPCHILDREN);
        SetWindowLongW(app->hwnd, GWL_EXSTYLE, app->windowed_ex);
        SetWindowPos(app->hwnd, HWND_NOTOPMOST, app->windowed_rc.left, app->windowed_rc.top,
                     app->windowed_rc.right - app->windowed_rc.left,
                     app->windowed_rc.bottom - app->windowed_rc.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        apply_topmost(app->hwnd, app->settings_.always_on_top);
        app->fullscreen = false;
    }
    apply_video_fill(app);
    layout_chrome(app);
    app->receiver.video().resize();
    if (app->fullscreen && app->panel.visible() && app->settings_.panel_topmost) {
        app->panel.apply_prefs(); // keep the control panel above the full-screen output
    }
}

void toggle_fullscreen(App *app) {
    set_fullscreen(app, !app->fullscreen);
}

void set_boost(bool on) {
    static bool boosted = false;
    if (on == boosted) {
        return;
    }
    boosted = on;
    SetPriorityClass(GetCurrentProcess(), on ? HIGH_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
    on ? timeBeginPeriod(1) : timeEndPeriod(1);
}

void show_video_surface(App *app) {
    set_boost(true);
    if (!IsWindowVisible(app->hwnd)) {
        ShowWindow(app->hwnd, SW_SHOWNORMAL); // someone started sharing while we sat in the tray
    }
    if (app->video_hwnd) {
        ShowWindow(app->video_hwnd, SW_SHOW);
    }
    layout_chrome(app);
    update_title(app);
    app->panel.refresh();
}

// Nothing is on air any more: back to the home screen. Sharing stopped doesn't close anything else.
void return_to_menu(App *app) {
    if (app->live()) {
        update_title(app);
        app->panel.refresh();
        return; // the other screen is still on air
    }
    app->receiver.video().set_frozen(false); // nothing left on air: a freeze has nothing to hold
    set_boost(false);
    if (app->video_hwnd) {
        ShowWindow(app->video_hwnd, SW_HIDE);
    }
    if (app->fullscreen) {
        set_fullscreen(app, false);
    }
    layout_chrome(app);
    update_title(app);
    app->panel.refresh();
    InvalidateRect(app->hwnd, nullptr, FALSE);
    UpdateWindow(app->hwnd);
}

// Home → Studio: the scene on air shows in the window with nothing shared, so text, title cards and backgrounds
// can be shown or recorded, and screens added later from the control panel.
void open_studio(App *app) {
    if (app->studio_open) {
        return;
    }
    app->studio_open = true;
    app->receiver.video().set_studio_open(true);
    airscreen::append_log("studio opened without a share");
    show_video_surface(app);
    if (app->settings_.panel_auto & 1) {
        app->panel.show(false);
    }
}

// Studio → Home. Anything still shared stays on air (the window then keeps showing it).
void close_studio(App *app) {
    if (!app->studio_open) {
        return;
    }
    if (app->recording && !app->mirroring && !app->receiver.video().computer_running()) {
        app->receiver.recorder().stop(); // a clip of the studio alone ends with it
        finish_recording(app, app->receiver.recorder().last_error());
    }
    app->studio_open = false;
    app->receiver.video().set_studio_open(false);
    return_to_menu(app);
}

// The iPad stopped mirroring.
void ipad_ended(App *app) {
    app->connected = false;
    app->mirroring = false;
    app->overlay_status = L"Ready to connect";
    // The PIN stays: iOS drops the connection the moment it shows its PIN prompt and reconnects once the PIN
    // is typed, so this disconnect is exactly when the PIN needs to be on screen. It goes when the device
    // reconnects, or after kPinMs.
    return_to_menu(app);
}

INT_PTR CALLBACK rename_dlg(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto *st = (NameDlgState *) GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_INITDIALOG: {
        st = (NameDlgState *) l;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) st);
        SetDlgItemTextW(h, IDC_NAME, st->initial.c_str());
        SendDlgItemMessageW(h, IDC_NAME, EM_SETSEL, 0, -1);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) {
            wchar_t buf[128] = {};
            GetDlgItemTextW(h, IDC_NAME, buf, 128);
            st->result = buf;
            st->ok = !st->result.empty();
            EndDialog(h, IDOK);
            return TRUE;
        }
        if (LOWORD(w) == IDCANCEL) {
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

void do_rename(App *app) {
    NameDlgState st;
    st.initial = app->utf16(app->settings_.name);
    if (DialogBoxParamW(app->inst, MAKEINTRESOURCEW(IDD_RENAME), app->hwnd, rename_dlg, (LPARAM) &st) == IDOK &&
        st.ok) {
        std::string name = app->utf8(st.result);
        if (app->receiver.rename(name)) {
            app->settings_.name = name;
            airscreen::save_settings(app->settings_);
            update_title(app);
        }
    }
}

// ---- Teaching studio ----

double scene_fade(App *app) {
    if (app->settings_.transition_kind == 0) {
        return 0.0;
    }
    return std::clamp(app->settings_.transition_ms, 100, 2000) / 1000.0;
}

// Quick changes (text on/off, screens) get a short soft fade, never a jump cut, unless cuts are chosen.
double toggle_fade(App *app) {
    return app->settings_.transition_kind == 0 ? 0.0 : 0.2;
}

// The countdown's text on air now, or false when none runs.
bool countdown_overlay(App *app, airscreen::Layer &out) {
    auto &t = app->timer;
    if (!t.on) {
        return false;
    }
    ULONGLONG now = GetTickCount64();
    std::wstring text;
    bool urgent = false;
    if (t.done_until) {
        text = t.waiting ? L"เริ่มเรียนกันเลย!" : L"หมดเวลา!";
        urgent = !t.waiting;
    } else {
        int left = (int) ((t.end > now ? t.end - now : 0) + 999) / 1000;
        text = airscreen::clock_text(left);
        urgent = !t.waiting && left <= 10;
        if (t.waiting) {
            text = (t.label.empty() ? std::wstring() : t.label + L"\n") + text;
        } else if (!t.label.empty()) {
            text = t.label + L"  " + text;
        }
    }
    // The waiting room's own title card has nothing behind the text; anywhere else it sits on a plate.
    out = airscreen::countdown_layer(text, t.pos, t.waiting, !(t.waiting && app->wait_builtin), urgent);
    return true;
}

// What goes on air: the scene (or the waiting room's title card) with the countdown over it.
airscreen::Scene on_air_scene(App *app) {
    airscreen::Scene s = app->wait_builtin ? airscreen::waiting_scene() : app->live_scene_;
    airscreen::Layer cd;
    if (countdown_overlay(app, cd)) {
        s.layers.push_back(cd);
        app->timer.shown = cd.text;
    }
    return s;
}

void push_live(App *app, double fade) {
    auto kind = (airscreen::TransitionKind) std::clamp(app->settings_.transition_kind, 0, 5);
    app->receiver.video().set_scene(on_air_scene(app), fade, kind);
    app->panel.refresh();
}

void open_studio(App *app);
void update_title(App *app);
void schedule_save(App *app);

void start_countdown(App *app, int seconds, const std::wstring &label, int pos, bool sound, bool waiting) {
    auto &t = app->timer;
    t.on = true;
    t.waiting = waiting;
    t.end = GetTickCount64() + (ULONGLONG) seconds * 1000;
    t.done_until = 0;
    t.label = label;
    t.pos = pos;
    t.sound = sound;
    if (!app->live()) {
        open_studio(app); // a countdown has to be on air to be seen
    }
    SetTimer(app->hwnd, kTimerClass, 200, nullptr);
    push_live(app, toggle_fade(app));
    update_title(app);
    airscreen::append_log(waiting ? "waiting room started" : "countdown started");
}

void stop_countdown(App *app) {
    if (!app->timer.on) {
        return;
    }
    app->timer = App::Countdown{};
    KillTimer(app->hwnd, kTimerClass);
    push_live(app, toggle_fade(app));
    update_title(app);
}

// The waiting room ends: early ("Start class"), when its time is up, or because another scene was chosen.
// `navigate` goes on to the scene the teacher picked for after it.
void end_waiting(App *app, bool navigate) {
    if (!app->timer.waiting) {
        return;
    }
    app->music.fade_out();
    SetTimer(app->hwnd, kTimerFade, 100, nullptr);
    app->wait_builtin = false;
    stop_countdown(app);
    if (navigate) {
        int next = app->profile_.index_of(app->profile_.wait.next);
        if (next < 0) {
            next = app->wait_return;
        }
        app->wait_switching = true;
        app->go_live((std::min)(next, (int) app->profile_.scenes.size() - 1));
        app->wait_switching = false;
    }
    airscreen::append_log("waiting room ended");
}

void start_waiting(App *app) {
    if (!airscreen::ask_waiting_room(app->dialog_owner(), app->profile_)) {
        return;
    }
    schedule_save(app); // the waiting room's choices are kept with the profile
    auto &w = app->profile_.wait;
    app->wait_return = app->live_;
    int scene = app->profile_.index_of(w.scene);
    app->wait_builtin = scene < 0;
    if (scene >= 0) {
        app->wait_switching = true;
        app->go_live(scene);
        app->wait_switching = false;
    }
    if (w.music_on && !w.music.empty()) {
        std::wstring err;
        if (!app->music.play(app->hwnd, w.music, w.volume, &err) && !err.empty()) {
            tray_balloon(app, L"Background music", err);
        }
    }
    start_countdown(app, w.minutes * 60, w.title, 0, true, true);
}

// Every 200 ms while a countdown runs: redraw it when the seconds change, ring when it's over.
void countdown_tick(App *app) {
    auto &t = app->timer;
    if (!t.on) {
        KillTimer(app->hwnd, kTimerClass);
        return;
    }
    ULONGLONG now = GetTickCount64();
    if (!t.done_until && now >= t.end) {
        t.done_until = now + (t.waiting ? 3000 : 6000);
        if (t.sound) {
            airscreen::play_chime();
        }
        if (t.waiting) {
            app->music.fade_out();
            SetTimer(app->hwnd, kTimerFade, 100, nullptr);
        }
    } else if (t.done_until && now >= t.done_until) {
        if (t.waiting) {
            end_waiting(app, true);
        } else {
            stop_countdown(app);
        }
        return;
    }
    airscreen::Layer cd;
    if (countdown_overlay(app, cd) && cd.text != t.shown) {
        push_live(app, 0);
    }
}

void App::set_zoom_hold(bool armed) {
    magnifier.set_style(settings_.zoom_pct, settings_.zoom_size);
    magnifier.set_armed(inst, armed);
    panel.refresh();
}

void App::add_countdown_time(int seconds) {
    if (!timer.on) {
        return;
    }
    ULONGLONG now = GetTickCount64();
    if (timer.done_until) {
        timer.done_until = 0; // over already: count again from now
        timer.end = now;
    }
    timer.end += (ULONGLONG) seconds * 1000;
    push_live(this, 0);
}

void schedule_save(App *app) {
    app->save_pending = true;
    SetTimer(app->hwnd, kTimerSave, kSaveMs, nullptr);
}

void save_now(App *app) {
    KillTimer(app->hwnd, kTimerSave);
    if (!app->save_pending) {
        return;
    }
    app->save_pending = false;
    std::string err;
    if (!airscreen::save_profile(app->profile_, &err)) {
        // Never in the way of teaching: the scenes stay in memory, and the next edit tries again.
        airscreen::append_log(("profile save failed: " + err).c_str());
        app->message = L"Scenes couldn't be saved: " + app->utf16(err);
    } else if (app->message.rfind(L"Scenes couldn't", 0) == 0) {
        app->message.clear();
    }
    app->panel.refresh();
}

void App::go_live(int index) {
    if (profile_.scenes.empty()) {
        return;
    }
    if (index < 0 || index >= (int) profile_.scenes.size()) {
        return;
    }
    if (timer.waiting && !wait_switching) {
        end_waiting(this, false); // choosing a scene during the waiting room starts class there
    }
    live_ = index;
    live_scene_ = profile_.scenes[(size_t) index];
    push_live(this, scene_fade(this));
    editor.live_changed();
}

void App::scene_changed(int index, bool to_air) {
    schedule_save(this);
    if (to_air && index == live_ && index < (int) profile_.scenes.size()) {
        live_scene_ = profile_.scenes[(size_t) index];
        push_live(this, 0); // an edit shows as it is made, no fade
    }
}

void App::scenes_changed() {
    schedule_save(this);
    int i = profile_.index_of(live_scene_.id);
    if (i < 0) {
        go_live((std::min)(live_, (int) profile_.scenes.size() - 1)); // the scene on air was deleted
    } else {
        live_ = i;
        live_scene_.name = profile_.scenes[(size_t) i].name;
    }
    layout_chrome(this);
    panel.refresh();
    editor.scenes_changed();
}

void App::run(airscreen::Action a) {
    using airscreen::Action;
    auto &v = receiver.video();
    switch (a) {
    case Action::ShowIPad:
        airscreen::show_only(live_scene_, airscreen::SourceKind::IPad);
        break;
    case Action::ShowComputer:
    case Action::ShowBoth:
        if (!v.computer_running()) {
            choose_computer(); // nothing to show yet: pick a display or window first
            if (!v.computer_running()) {
                return;
            }
        }
        if (a == Action::ShowComputer) {
            airscreen::show_only(live_scene_, airscreen::SourceKind::Computer);
        } else {
            airscreen::show_both(live_scene_, profile_);
        }
        break;
    case Action::SwapScreens:
        airscreen::swap_screens(live_scene_);
        break;
    case Action::ToggleSecondary:
        airscreen::toggle_secondary(live_scene_);
        break;
    case Action::ToggleText:
        airscreen::toggle_text(live_scene_);
        break;
    case Action::ShowText:
        airscreen::set_text_visible(live_scene_, true);
        break;
    case Action::HideText:
        airscreen::set_text_visible(live_scene_, false);
        break;
    case Action::ToggleBox:
        airscreen::toggle_box(live_scene_);
        break;
    case Action::ToggleExtras:
        airscreen::toggle_extras(live_scene_);
        break;
    case Action::NextScene:
    case Action::PrevScene: {
        int n = (int) profile_.scenes.size();
        go_live((live_ + (a == Action::NextScene ? 1 : n - 1)) % n);
        return;
    }
    case Action::ToggleRecord:
        toggle_recording(this);
        return;
    case Action::PauseRecord:
        toggle_pause(this);
        return;
    case Action::TogglePanel:
        panel.toggle();
        return;
    case Action::Preview:
        open_editor(true);
        return;
    case Action::EditText:
        airscreen::edit_live_text(dialog_owner(), this);
        return;
    case Action::Freeze: {
        auto &v = receiver.video();
        if (!v.frozen() && !live()) {
            return; // nothing on air to hold
        }
        v.set_frozen(!v.frozen());
        airscreen::append_log(v.frozen() ? "picture frozen" : "picture live again");
        update_title(this);
        panel.refresh();
        return;
    }
    case Action::Laser:
        laser.set_style(settings_.laser_color, settings_.laser_size);
        laser.set_on(inst, !laser.on());
        panel.refresh();
        if (hwnd && !live()) {
            InvalidateRect(hwnd, nullptr, FALSE); // the Laser button on the home screen
        }
        return;
    case Action::Zoom:
        magnifier.set_style(settings_.zoom_pct, settings_.zoom_size);
        magnifier.set_on(inst, !magnifier.on());
        airscreen::append_log(magnifier.on() ? "magnifier on" : "magnifier off");
        panel.refresh();
        return;
    case Action::Spotlight:
        if (spotlight.on()) {
            spotlight.off();
        } else {
            spotlight.set_dim(settings_.spot_dim);
            spotlight.choose(inst);
        }
        panel.refresh();
        return;
    case Action::Countdown:
        if (timer.waiting) {
            MessageBoxW(dialog_owner(), L"The waiting room's countdown is running. Press Start class to end it first.",
                        L"AirScreen", MB_OK | MB_ICONINFORMATION);
        } else if (timer.on) {
            stop_countdown(this);
        } else if (airscreen::ask_countdown(dialog_owner(), settings_)) {
            airscreen::save_settings(settings_);
            start_countdown(this, settings_.countdown_secs, utf16(settings_.countdown_label), settings_.countdown_pos,
                            settings_.countdown_sound, false);
        }
        panel.refresh();
        return;
    case Action::WaitingRoom:
        if (timer.waiting) {
            end_waiting(this, true);
        } else {
            if (timer.on) {
                stop_countdown(this);
            }
            start_waiting(this);
        }
        panel.refresh();
        return;
    default:
        if (a >= Action::Scene1 && a <= Action::Scene9) {
            go_live((int) a - (int) Action::Scene1);
        }
        return;
    }
    push_live(this, toggle_fade(this));
}

void App::set_live_text(uint32_t layer_id, const std::wstring &text, bool show, bool keep) {
    airscreen::Layer *l = layer_id ? live_scene_.find(layer_id) : nullptr;
    if (!l) {
        airscreen::Layer t = airscreen::make_layer(airscreen::LayerType::Text, profile_);
        t.name = L"Title";
        t.x = 0.04f, t.y = 0.035f, t.w = 0.92f, t.h = 0.105f;
        live_scene_.layers.push_back(t);
        l = &live_scene_.layers.back();
    }
    l->text = text;
    l->visible = show;
    push_live(this, toggle_fade(this));
    if (keep && live_ < (int) profile_.scenes.size()) {
        airscreen::Scene &saved = profile_.scenes[(size_t) live_];
        if (airscreen::Layer *sl = saved.find(l->id)) {
            sl->text = text;
            sl->visible = show;
        } else {
            saved.layers.push_back(*l);
        }
        schedule_save(this);
        editor.scenes_changed();
    }
}

airscreen::TeachStatus App::status() {
    airscreen::TeachStatus st;
    auto &v = receiver.video();
    st.ipad = mirroring && v.has_frame();
    st.ipad_name = utf16(receiver.client_name());
    st.computer = v.computer_live();
    st.computer_wait = v.computer_running() && !st.computer;
    st.computer_name = computer_name;
    st.recording = recording;
    st.paused = recording && receiver.recorder().paused();
    st.rec_seconds = recording ? receiver.recorder().seconds() : 0;
    st.mic = receiver.recorder().mic_running();
    st.laser = laser.on();
    st.frozen = v.frozen();
    st.zoom = magnifier.on();
    st.zoom_hold = magnifier.armed();
    st.spotlight = spotlight.on();
    st.countdown = timer.on;
    st.waiting = timer.waiting;
    if (timer.on) {
        ULONGLONG now = GetTickCount64();
        st.countdown_text = timer.done_until ? L"0:00"
                                             : airscreen::clock_text((int) ((timer.end > now ? timer.end - now : 0) + 999) / 1000);
    }
    st.message = message;
    return st;
}

void App::choose_computer() {
    if (!airscreen::ScreenCapture::supported()) {
        MessageBoxW(dialog_owner(), L"Sharing the computer screen needs Windows 10 version 1903 or later.",
                    L"AirScreen", MB_OK | MB_ICONINFORMATION);
        return;
    }
    airscreen::CaptureTarget t;
    if (!airscreen::pick_capture_target(dialog_owner(), this, t)) {
        return;
    }
    std::string err;
    computer_name = t.name;
    if (!receiver.video().start_computer(t, settings_.capture_cursor, settings_.capture_fps, &err)) {
        computer_name.clear();
        message = L"The computer screen couldn't be shared: " + utf16(err);
        airscreen::append_log(("computer capture failed: " + err).c_str());
        MessageBoxW(dialog_owner(), message.c_str(), L"AirScreen", MB_OK | MB_ICONWARNING);
    } else {
        message.clear();
        airscreen::append_log(("computer capture started: " + utf8(t.name)).c_str());
    }
    panel.refresh(); // "starting" until the first picture arrives (ComputerReady)
}

// Stops the computer screen; with nothing else on air a recording ends here too, as when the iPad leaves.
void computer_ended(App *app, const std::wstring &why) {
    app->receiver.video().stop_computer();
    app->computer_name.clear();
    app->message = why;
    if (app->recording && !app->mirroring) {
        app->receiver.recorder().stop();
        finish_recording(app, app->receiver.recorder().last_error());
    }
    return_to_menu(app);
}

void App::stop_computer() {
    computer_ended(this, L"");
}

void App::switch_profile(const std::wstring &name) {
    if (name == profile_.name) {
        return;
    }
    save_now(this);
    airscreen::Profile p;
    std::string err;
    if (!airscreen::load_profile(name, p, &err)) {
        MessageBoxW(dialog_owner(), (L"That profile couldn't be opened: " + utf16(err)).c_str(), L"AirScreen",
                    MB_OK | MB_ICONWARNING);
        return;
    }
    profile_ = std::move(p);
    settings_.profile = utf8(profile_.name);
    airscreen::save_settings(settings_);
    live_ = -1;
    go_live(profile_.default_index());
    scenes_changed();
}

void App::layout(airscreen::DualLayout l) {
    airscreen::dual_layout(live_scene_, profile_, l);
    push_live(this, toggle_fade(this));
}

void App::keep_live_changes() {
    if (live_ < (int) profile_.scenes.size()) {
        profile_.scenes[(size_t) live_] = live_scene_;
        schedule_save(this);
        editor.scenes_changed();
    }
}

// Shortcuts: always active in AirScreen's own windows, and in every app when the setting is on. Windows
// refuses a combination another app already holds; those are listed in the settings rather than failing
// silently.
void register_hotkeys(App *app) {
    for (int i = 0; i < app->registered_hotkeys; ++i) {
        UnregisterHotKey(app->hwnd, i + 1);
    }
    app->registered_hotkeys = 0;
    app->hotkey_problems_.clear();
    app->hotkeys = airscreen::load_hotkeys(app->settings_.hotkey_map);
    for (size_t i = 0; i < app->hotkeys.size(); ++i) {
        const auto &k = app->hotkeys[i];
        if (!k.vk) {
            continue;
        }
        // The pointer tools are used while another app (slides, a PDF, a browser) is in front, so their
        // shortcuts always work everywhere; the rest only when the teacher asked for that.
        bool pointer = k.action == airscreen::Action::Laser || k.action == airscreen::Action::Zoom ||
                       k.action == airscreen::Action::Spotlight;
        if (!app->settings_.hotkeys && !pointer) {
            continue;
        }
        if (!RegisterHotKey(app->hwnd, (int) i + 1, k.mods | MOD_NOREPEAT, k.vk)) {
            app->hotkey_problems_ += airscreen::hotkey_text(k.mods, k.vk) + L" (" + airscreen::action_label(k.action) +
                                     L") is taken by another app.\n";
        }
    }
    app->registered_hotkeys = (int) app->hotkeys.size();
}

void App::prefs_changed() {
    register_hotkeys(this);
    laser.set_style(settings_.laser_color, settings_.laser_size);
    magnifier.set_style(settings_.zoom_pct, settings_.zoom_size);
    spotlight.set_dim(settings_.spot_dim);
    panel.apply_prefs();
    if (editor.is_open()) {
        airscreen::hide_from_capture(editor.hwnd(), settings_.hide_controls);
    }
    if (dash_hwnd) {
        airscreen::hide_from_capture(dash_hwnd, settings_.hide_controls);
    }
}

// A key pressed in one of AirScreen's windows, matched against the shortcuts. Never while typing in a box.
bool local_shortcut(App *app, const MSG &msg) {
    if (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN) {
        return false;
    }
    HWND root = GetAncestor(msg.hwnd, GA_ROOT);
    if (root != app->hwnd && root != app->panel.hwnd() && root != app->editor.hwnd()) {
        return false;
    }
    wchar_t cls[32] = {};
    GetClassNameW(msg.hwnd, cls, 32);
    if (!_wcsicmp(cls, L"Edit") || !_wcsicmp(cls, L"msctls_hotkey32") || !_wcsicmp(cls, L"ComboBox")) {
        return false;
    }
    UINT mods = 0;
    mods |= (GetKeyState(VK_CONTROL) & 0x8000) ? MOD_CONTROL : 0;
    mods |= (GetKeyState(VK_MENU) & 0x8000) ? MOD_ALT : 0;
    mods |= (GetKeyState(VK_SHIFT) & 0x8000) ? MOD_SHIFT : 0;
    mods |= ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) ? MOD_WIN : 0;
    if (!mods) {
        return false;
    }
    for (const auto &k : app->hotkeys) {
        if (k.vk && k.vk == (UINT) msg.wParam && k.mods == mods) {
            app->run(k.action);
            return true;
        }
    }
    return false;
}

HMENU build_scene_menu(App *app) {
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < app->profile_.scenes.size() && i < 10; ++i) {
        std::wstring label;
        for (wchar_t c : app->profile_.scenes[i].name) {
            label += c == L'&' ? std::wstring(L"&&") : std::wstring(1, c); // a literal "&" in a menu
        }
        if (i < 9) {
            label += L"\t" + std::to_wstring(i + 1);
        }
        AppendMenuW(m, MF_STRING | ((int) i == app->live_ ? MF_CHECKED : 0), IDM_SCENE_BASE + (UINT) i,
                    label.c_str());
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_SCENE_EDIT, L"Edit scenes…");
    AppendMenuW(m, MF_STRING, IDM_PREVIEW, L"Preview…");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    const int sizes[3] = {1080, 1440, 2160};
    const wchar_t *names[3] = {L"Canvas 1080p (smaller files)", L"Canvas 1440p", L"Canvas 4K (sharpest)"};
    for (int i = 0; i < 3; ++i) {
        // A different canvas size mid-clip would split the file; change it between recordings.
        AppendMenuW(m, MF_STRING | (app->settings_.canvas_h == sizes[i] ? MF_CHECKED : 0) |
                           (app->recording ? MF_GRAYED : 0),
                    IDM_CANVAS_BASE + i, names[i]);
    }
    return m;
}

// AirScreen's own settings: the main settings menu and the control panel's "AirScreen settings" share them.
void append_app_items(App *app, HMENU m) {
    AppendMenuW(m, MF_POPUP, (UINT_PTR) build_mic_menu(app),
                app->settings_.mic_enabled ? L"Microphone in clips (on)\tCtrl+M" : L"Microphone in clips (off)\tCtrl+M");
    AppendMenuW(m, MF_STRING, IDM_REC_FOLDER, L"Open recordings folder");
    AppendMenuW(m, MF_STRING, IDM_REC_DIR, L"Save recordings in…");
    AppendMenuW(m, MF_STRING | (app->settings_.rec_ask ? MF_CHECKED : 0), IDM_REC_ASK,
                L"Ask for a name before recording");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (app->settings_.high_quality ? MF_CHECKED : 0), IDM_QUALITY,
                L"High quality (4K, HEVC)");
    AppendMenuW(m, MF_STRING | (app->settings_.smooth ? MF_CHECKED : 0), IDM_SMOOTH,
                L"Smooth playback (+60 ms delay)");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_TRAY_RENAME, L"Rename receiver…");
    AppendMenuW(m, MF_STRING | (app->settings_.always_on_top ? MF_CHECKED : 0), IDM_TRAY_TOP, L"Always on top");
    AppendMenuW(m, MF_STRING | (app->settings_.require_pin ? MF_CHECKED : 0), IDM_TRAY_PIN, L"Require pairing PIN");
    AppendMenuW(m, MF_STRING | (app->fullscreen ? MF_CHECKED : 0), IDM_TRAY_FULL, L"Fullscreen");
    AppendMenuW(m, MF_STRING | (app->settings_.fill_screen ? MF_CHECKED : 0), IDM_TRAY_FILL,
                L"Fill screen (no black bars)");
    AppendMenuW(m, MF_STRING | (airscreen::start_with_windows() ? MF_CHECKED : 0), IDM_TRAY_STARTUP,
                L"Start with Windows");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_TRAY_FIREWALL, L"Allow through firewall");
    AppendMenuW(m, MF_STRING, IDM_TRAY_LOG, L"Open log file");
    AppendMenuW(m, MF_STRING, IDM_UPDATE_AUTO, L"Check for updates now");
    if (!app->update_version.empty()) {
        std::wstring get = L"Install AirScreen " + app->update_version + L" (required)…";
        AppendMenuW(m, MF_STRING, IDM_UPDATE_GET, get.c_str());
    }
}

// Opens the release page of the newer version (only ever this project's, as update.cpp checks).
void open_update_page(App *app) {
    std::wstring url = app->update_url.empty() ? std::wstring(airscreen::kReleasesUrl) : app->update_url;
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// Checks GitHub Releases respecting the user's selected channel (Stable / Preview).
void check_updates_now(App *app) {
    auto ch = app->settings_.update_channel == 1 ? airscreen::UpdateChannel::Preview : airscreen::UpdateChannel::Stable;
    airscreen::check_for_update_async(app->hwnd, WM_AIR_UPDATE, AIRSCREEN_VERSION, ch);
}

struct UpdateDlg {
    App *app;
    std::string version;
    bool busy = false;
};

INT_PTR CALLBACK update_dlg(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto *st = (UpdateDlg *) GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_INITDIALOG: {
        st = (UpdateDlg *) l;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) st);
        std::wstring v = st->app->utf16(st->version);
        std::wstring text = L"AirScreen " + v + L" is out, and everyone needs to move to it to keep using AirScreen.\n\n"
                            L"It downloads from AirScreen's GitHub page, is checked against its published checksum, and "
                            L"installs in about a minute; AirScreen then starts again by itself. Your settings, scenes "
                            L"and recordings are kept.";
        SetDlgItemTextW(h, IDC_UP_TEXT, text.c_str());
        SendDlgItemMessageW(h, IDC_UP_PROGRESS, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
        SetForegroundWindow(h);
        return TRUE;
    }
    case WM_AIR_DOWNLOAD:
        if (w <= 100) {
            SendDlgItemMessageW(h, IDC_UP_PROGRESS, PBM_SETPOS, w, 0);
            wchar_t t[32];
            swprintf_s(t, L"%u%%", (unsigned) w);
            SetDlgItemTextW(h, IDOK, t);
            return TRUE;
        }
        {
            std::unique_ptr<std::wstring> s((std::wstring *) l);
            st->busy = false;
            EnableWindow(GetDlgItem(h, IDOK), TRUE);
            if (w == airscreen::kUpdateReady && s) {
                SetDlgItemTextW(h, IDC_UP_TEXT, L"Downloaded and verified. Starting the installer: if Windows asks, "
                                                L"choose Yes to let it install.");
                if (airscreen::run_installer(*s)) {
                    airscreen::append_log("update installer started; closing for it");
                    EndDialog(h, IDOK);
                } else {
                    SetDlgItemTextW(h, IDC_UP_TEXT,
                                    L"Windows didn't let the installer start. Press Update now to try again (choose Yes "
                                    L"when Windows asks), or get it from the download page.");
                    SetDlgItemTextW(h, IDOK, L"Update now");
                }
            } else {
                std::wstring why = s ? *s : std::wstring(L"unknown error");
                SetDlgItemTextW(h, IDC_UP_TEXT,
                                (L"The update couldn't be downloaded: " + why +
                                 L".\n\nCheck the internet connection and try again, or get it from the download page.")
                                    .c_str());
                SetDlgItemTextW(h, IDOK, L"Try again");
                SendDlgItemMessageW(h, IDC_UP_PROGRESS, PBM_SETPOS, 0, 0);
            }
        }
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDOK:
            if (!st->busy) {
                st->busy = true;
                EnableWindow(GetDlgItem(h, IDOK), FALSE);
                SetDlgItemTextW(h, IDOK, L"Downloading…");
                SetDlgItemTextW(h, IDC_UP_TEXT, (L"Downloading AirScreen " + st->app->utf16(st->version) +
                                                 L" from GitHub…").c_str());
                airscreen::download_update_async(h, WM_AIR_DOWNLOAD, st->version);
            }
            return TRUE;
        case IDC_UP_PAGE: {
            std::wstring url = st->app->update_url.empty() ? std::wstring(airscreen::kReleasesUrl) : st->app->update_url;
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

// Presents update dialog without ever interrupting active lessons/recordings/streams
// and without force-quitting the app when the user declines.
void require_update(App *app) {
    if (app->required_version.empty() || app->update_dialog_open) {
        return;
    }
    if (app->live() || app->recording || app->streaming || app->timer.on) {
        if (!app->update_pending) {
            app->update_pending = true;
            tray_balloon(app, L"AirScreen " + app->update_version + L" is available",
                         L"Ready to install whenever you finish on air or recording.");
        }
        return;
    }
    app->update_pending = false;
    app->update_dialog_open = true;
    if (!IsWindowVisible(app->hwnd) || IsIconic(app->hwnd)) {
        ShowWindow(app->hwnd, SW_RESTORE);
    }
    UpdateDlg st{app, app->required_version};
    INT_PTR r = DialogBoxParamW(app->inst, MAKEINTRESOURCEW(IDD_UPDATE), app->hwnd, update_dlg, (LPARAM) &st);
    app->update_dialog_open = false;
    if (r == IDOK) {
        airscreen::append_log("closing for verified update installer");
        DestroyWindow(app->hwnd);
    } else {
        airscreen::append_log("update deferred by user");
    }
}

HMENU App::app_menu() {
    HMENU m = CreatePopupMenu();
    append_app_items(this, m);
    return m;
}

void popup_settings_menu(App *app, POINT screen_pt, bool tray) {
    HMENU m = CreatePopupMenu();
    if (tray) {
        AppendMenuW(m, MF_STRING, IDM_TRAY_SHOW, L"Show AirScreen");
    }
    bool computer = app->receiver.video().computer_running();
    if (app->studio_open) {
        AppendMenuW(m, MF_STRING, IDM_STUDIO_CLOSE, L"Back to home\tEsc");
    } else if (!app->live()) {
        AppendMenuW(m, MF_STRING, IDM_STUDIO_OPEN, L"Open studio (no sharing needed)");
    }
    AppendMenuW(m, MF_STRING, IDM_REC_TOGGLE,
                app->recording ? L"Stop recording\tCtrl+R" : L"Record clip\tCtrl+R");
    if (app->recording) {
        AppendMenuW(m, MF_STRING, IDM_REC_PAUSE,
                    app->receiver.recorder().paused() ? L"Resume recording\tCtrl+Shift+R" : L"Pause recording\tCtrl+Shift+R");
    }
    AppendMenuW(m, MF_POPUP, (UINT_PTR) build_scene_menu(app), L"Scenes");
    AppendMenuW(m, MF_STRING | (app->dash_hwnd && IsWindowVisible(app->dash_hwnd) ? MF_CHECKED : 0), IDM_DASHBOARD,
                L"Open Dashboard (Audio, Stream, Settings…)\tCtrl+D");
    AppendMenuW(m, MF_STRING | (app->panel.visible() ? MF_CHECKED : 0), IDM_PANEL, L"Teaching controls\tCtrl+T");
    AppendMenuW(m, MF_STRING, IDM_TEACH_PREFS, L"Teaching settings…");
    AppendMenuW(m, MF_STRING, IDM_COMPUTER, computer ? L"Share something else on this PC…" : L"Share the computer screen…");
    if (computer) {
        AppendMenuW(m, MF_STRING, IDM_COMPUTER_STOP, L"Stop sharing the computer screen");
    }
    append_app_items(app, m);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (app->settings_.title_bar ? MF_CHECKED : 0), IDM_TITLE_BAR,
                L"Show title bar (it shows in a shared window)");
    if (!tray) {
        AppendMenuW(m, MF_STRING, IDM_MINIMIZE, L"Minimize");
    }
    AppendMenuW(m, MF_STRING, IDM_TRAY_EXIT, L"Exit");
    SetForegroundWindow(app->hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, screen_pt.x, screen_pt.y, 0, app->hwnd, nullptr);
    DestroyMenu(m);
}

void show_tray_menu(App *app) {
    POINT pt;
    GetCursorPos(&pt);
    popup_settings_menu(app, pt, true);
}

// "This PC  192.168.1.20  ·  Wi-Fi": the address of the adapter that reaches the router, so when the iPad
// can't see the PC it's easy to check both are on the same network.
std::wstring network_hint() {
    ULONG size = 16 * 1024;
    std::vector<BYTE> buf(size);
    auto *list = (IP_ADAPTER_ADDRESSES *) buf.data();
    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size) == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        list = (IP_ADAPTER_ADDRESSES *) buf.data();
    }
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, list, &size) != NO_ERROR) {
        return {};
    }
    for (auto *a = list; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || !a->FirstGatewayAddress ||
            !a->FirstUnicastAddress) {
            continue;
        }
        auto *sin = (sockaddr_in *) a->FirstUnicastAddress->Address.lpSockaddr;
        wchar_t ip[32];
        const BYTE *b = (const BYTE *) &sin->sin_addr;
        swprintf_s(ip, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
        return std::wstring(L"This PC  ") + ip + L"   ·   " + a->FriendlyName;
    }
    return {};
}

void paint_dashboard(App *app, HWND target, airscreen::ShellUi &ui, airscreen::HitResult hov, HDC hdc, RECT rc) {
    airscreen::UiView v;
    v.tab = app->active_tab;
    v.name = app->utf16(app->settings_.name);
    v.status = app->overlay_status;
    v.pin = app->overlay_pin;
    v.connected = app->connected;
    v.computer_live = app->receiver.video().computer_live();
    v.computer_name = app->computer_name;
    v.recording = app->recording;
    v.rec_paused = app->recording && app->receiver.recorder().paused();
    v.rec_seconds = app->recording ? app->receiver.recorder().seconds() : 0.0;
    v.streaming = app->streaming;
    v.always_on_top = app->settings_.always_on_top;
    v.require_pin = app->settings_.require_pin;
    v.strict_trust = app->settings_.strict_trust;
    v.fullscreen = app->fullscreen;
    v.dark = app->settings_.effective_dark_mode();
    v.theme_mode = app->settings_.theme_mode;
    v.laser = app->laser.on();
    v.annotate = app->annotation.active();
    v.magnifier = app->magnifier.on();
    v.spotlight = app->spotlight.on();
    v.mic_on = app->settings_.mic_enabled;
    v.desktop_audio_on = app->receiver.desktop_audio_running();
    v.update = app->update_version;
    v.failed = app->start_failed;
    v.raop_port = app->receiver.raop_port();
    static std::wstring net = network_hint();
    v.network_hint = net;
    v.detail = app->overlay_detail;

    // Studio scenes & config
    for (size_t i = 0; i < app->profile_.scenes.size() && i < 6; ++i) {
        v.scenes.push_back({app->profile_.scenes[i].name, (int) i == app->live_});
    }
    v.transition_kind = app->settings_.transition_kind;
    v.canvas_h = app->settings_.canvas_h;

    // Recording config & disk info
    v.rec_format = app->settings_.rec_format;
    v.rec_codec = app->settings_.rec_codec;
    v.rec_quality = app->settings_.rec_quality;
    v.rec_dir = recordings_dir(app);
    uint64_t fb = airscreen::free_bytes(v.rec_dir);
    uint64_t bph = airscreen::Recorder::bytes_per_hour(app->settings_.canvas_h);
    v.disk_space_text = fb ? (L"Available disk space: " + airscreen::format_bytes(fb) + L" (" +
                              airscreen::format_duration(fb, bph) + L" estimated)")
                           : L"Disk space unavailable";

    // Streaming config & integrations
    v.stream_url_redacted = app->utf16(airscreen::Streamer::redact_url(app->settings_.stream_url));
    v.stream_bitrate_kbps = app->settings_.stream_bitrate_kbps;
    v.stream_stats = app->streamer.stats();
    v.integrations = app->integrations;

    // Live telemetry, devices, USB, and Audio Mixer
    v.telemetry = airscreen::Diagnostics::instance().snapshot();
    v.devices = app->receiver.devices().list_devices();
    v.usb = app->receiver.devices().usb_diagnostics();
    for (int i = 0; i < 3; ++i) {
        v.mixer_cfg[i] = app->receiver.mixer().config((airscreen::MixerChannelId) i);
        v.mixer_meter[i] = app->receiver.mixer().meter((airscreen::MixerChannelId) i);
    }

    // Settings & Privacy paths
    v.quality_profile = app->settings_.quality_profile;
    v.network_mode = app->settings_.network_mode;
    v.power_mode = app->settings_.power_mode;
    v.update_channel = app->settings_.update_channel;
    v.update_policy = app->settings_.update_policy;
    v.app_data_path = airscreen::app_data_dir();

    ui.paint(target, hdc, rc, v, hov);
}

void paint_idle(App *app, HDC hdc, RECT rc) {
    paint_dashboard(app, app->hwnd, app->shell, app->hover, hdc, rc);
}

void refresh_dashboards(App *app) {
    if (app->hwnd && !app->live()) {
        InvalidateRect(app->hwnd, nullptr, FALSE);
    }
    if (app->dash_hwnd && IsWindowVisible(app->dash_hwnd)) {
        InvalidateRect(app->dash_hwnd, nullptr, FALSE);
    }
}

LRESULT CALLBACK dash_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

void open_dashboard_window(App *app) {
    if (!app->dash_hwnd) {
        WNDCLASSEXW wc = {sizeof(wc)};
        if (!GetClassInfoExW(app->inst, L"AirScreenDashboard", &wc)) {
            wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
            wc.lpfnWndProc = dash_proc;
            wc.hInstance = app->inst;
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            wc.hIcon = app->icon;
            wc.hIconSm = app->icon_sm;
            wc.hbrBackground = (HBRUSH) GetStockObject(BLACK_BRUSH);
            wc.lpszClassName = L"AirScreenDashboard";
            RegisterClassExW(&wc);
        }
        app->dash_shell.startup();
        app->dash_hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"AirScreenDashboard", L"AirScreen Studio — Dashboard",
                                         WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 980, 660, nullptr, nullptr,
                                         app->inst, nullptr);
        if (!app->dash_hwnd) {
            return;
        }
        set_dark_title(app->dash_hwnd);
        airscreen::hide_from_capture(app->dash_hwnd, app->settings_.hide_controls);
    }
    set_dark_title(app->dash_hwnd);
    ShowWindow(app->dash_hwnd, IsIconic(app->dash_hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(app->dash_hwnd);
    SetTimer(app->dash_hwnd, kTimerDash, 200, nullptr);
    InvalidateRect(app->dash_hwnd, nullptr, FALSE);
}

void App::open_dashboard() {
    open_dashboard_window(this);
}

void handle_tray_cmd(App *app, UINT id) {
    switch (id) {
    case IDM_TRAY_SHOW:
        ShowWindow(app->hwnd, SW_RESTORE);
        SetForegroundWindow(app->hwnd);
        break;
    case IDM_TRAY_RENAME:
        do_rename(app);
        break;
    case IDM_TRAY_TOP:
        app->settings_.always_on_top = !app->settings_.always_on_top;
        airscreen::save_settings(app->settings_);
        if (!app->fullscreen) {
            apply_topmost(app->hwnd, app->settings_.always_on_top);
        }
        break;
    case IDM_TRAY_PIN:
        app->settings_.require_pin = !app->settings_.require_pin;
        app->receiver.set_require_pin(app->settings_.require_pin);
        airscreen::save_settings(app->settings_);
        break;
    case IDM_TRAY_FULL:
        toggle_fullscreen(app);
        break;
    case IDM_TRAY_FILL:
        app->settings_.fill_screen = !app->settings_.fill_screen;
        airscreen::save_settings(app->settings_);
        apply_video_fill(app);
        break;
    case IDM_TRAY_STARTUP:
        airscreen::set_start_with_windows(!airscreen::start_with_windows());
        break;
    case IDM_REC_TOGGLE:
        toggle_recording(app);
        break;
    case IDM_REC_PAUSE:
        toggle_pause(app);
        break;
    case IDM_SCENE_EDIT:
        app->open_editor(false);
        break;
    case IDM_PREVIEW:
        app->open_editor(true);
        break;
    case IDM_PANEL:
        app->panel.toggle();
        break;
    case IDM_DASHBOARD:
        if (app->dash_hwnd && IsWindowVisible(app->dash_hwnd)) {
            KillTimer(app->dash_hwnd, kTimerDash);
            ShowWindow(app->dash_hwnd, SW_HIDE);
        } else {
            open_dashboard_window(app);
        }
        break;
    case IDM_COMPUTER:
        app->choose_computer();
        break;
    case IDM_COMPUTER_STOP:
        app->stop_computer();
        break;
    case IDM_TEACH_PREFS:
        app->open_settings();
        break;
    case IDM_MIC_OFF:
    case IDM_MIC_DEFAULT:
        app->settings_.mic_enabled = id == IDM_MIC_DEFAULT;
        if (id == IDM_MIC_DEFAULT) {
            app->settings_.mic_device.clear();
        }
        airscreen::save_settings(app->settings_);
        apply_mic(app);
        break;
    case IDM_REC_FOLDER: {
        auto dir = recordings_dir(app);
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case IDM_REC_ASK:
        app->settings_.rec_ask = !app->settings_.rec_ask;
        airscreen::save_settings(app->settings_);
        break;
    case IDM_REC_DIR:
        if (airscreen::choose_recordings_folder(app->dialog_owner(), app->settings_)) {
            airscreen::save_settings(app->settings_);
        }
        break;
    case IDM_QUALITY:
        app->settings_.high_quality = !app->settings_.high_quality;
        airscreen::save_settings(app->settings_);
        app->receiver.set_high_quality(app->settings_.high_quality);
        if (app->connected) {
            MessageBoxW(app->hwnd, L"Stop and restart mirroring on the iPhone to apply the new quality.",
                        L"AirScreen", MB_OK | MB_ICONINFORMATION);
        }
        break;
    case IDM_SMOOTH:
        app->settings_.smooth = !app->settings_.smooth;
        airscreen::save_settings(app->settings_);
        app->receiver.set_smooth(app->settings_.smooth);
        break;
    case IDM_TRAY_FIREWALL:
        if (!airscreen::ensure_firewall_rule()) {
            MessageBoxW(app->hwnd, L"Could not add a firewall rule. Allow AirScreen when Windows asks, or run as administrator.",
                        L"AirScreen", MB_OK | MB_ICONINFORMATION);
        } else {
            MessageBoxW(app->hwnd, L"Firewall rule added for AirScreen.", L"AirScreen", MB_OK);
        }
        break;
    case IDM_STUDIO_OPEN:
        open_studio(app);
        break;
    case IDM_STUDIO_CLOSE:
        close_studio(app);
        break;
    case IDM_TITLE_BAR:
        app->settings_.title_bar = !app->settings_.title_bar;
        airscreen::save_settings(app->settings_);
        apply_title_bar(app);
        break;
    case IDM_MINIMIZE:
        ShowWindow(app->hwnd, SW_MINIMIZE);
        break;
    case IDM_UPDATE_GET:
        require_update(app);
        return; // may have closed the window
    case IDM_UPDATE_AUTO:
        check_updates_now(app);
        tray_balloon(app, L"Checking for updates", L"AirScreen " AIRSCREEN_VERSION L" is asking GitHub for the newest release.");
        break;
    case IDM_TRAY_LOG: {
        auto p = app->utf16(airscreen::log_path());
        ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case IDM_TRAY_EXIT:
        DestroyWindow(app->hwnd);
        return;
    default:
        if (id >= IDM_SCENE_BASE && id < IDM_SCENE_BASE + 10) {
            app->go_live((int) (id - IDM_SCENE_BASE));
        } else if (id >= IDM_CANVAS_BASE && id < IDM_CANVAS_BASE + 3) {
            const int sizes[3] = {1080, 1440, 2160};
            app->settings_.canvas_h = sizes[id - IDM_CANVAS_BASE];
            airscreen::save_settings(app->settings_);
            app->receiver.video().set_canvas(app->settings_.canvas_h);
        } else if (id >= IDM_MIC_DEV_BASE && id < IDM_MIC_DEV_BASE + app->mics.size()) {
            app->settings_.mic_device = app->utf8(app->mics[id - IDM_MIC_DEV_BASE].id);
            app->settings_.mic_enabled = true;
            airscreen::save_settings(app->settings_);
            apply_mic(app);
        } else if (id >= IDM_MIC_GAIN_BASE && id < IDM_MIC_GAIN_BASE + sizeof(kMicGains) / sizeof(kMicGains[0])) {
            app->settings_.mic_gain_pct = kMicGains[id - IDM_MIC_GAIN_BASE];
            airscreen::save_settings(app->settings_);
            apply_mic(app);
        }
        break;
    }
    if (app->hwnd) {
        InvalidateRect(app->hwnd, nullptr, FALSE);
    }
}

void apply_hit(App *app, airscreen::HitResult hit, bool from_dashboard = false) {
    if ((!from_dashboard && app->live()) || hit.kind == airscreen::UiHit::None) {
        return;
    }
    using airscreen::UiHit;
    switch (hit.kind) {
    case UiHit::NavTab:
        app->active_tab = (airscreen::NavTab) std::clamp(hit.param, 0, (int) airscreen::NavTab::Count - 1);
        if (app->active_tab == airscreen::NavTab::Streaming) {
            app->integrations = airscreen::Streamer::probe_integrations();
        }
        break;
    case UiHit::Rename:
        do_rename(app);
        break;
    case UiHit::OpenStudio:
        open_studio(app);
        break;
    case UiHit::ShareComputer:
        app->choose_computer();
        break;
    case UiHit::StopComputer:
        app->stop_computer();
        break;
    case UiHit::ToggleRecord:
        toggle_recording(app);
        break;
    case UiHit::PauseRecord:
        toggle_pause(app);
        break;
    case UiHit::OpenRecFolder:
        handle_tray_cmd(app, IDM_REC_FOLDER);
        break;
    case UiHit::ChooseRecFolder:
        handle_tray_cmd(app, IDM_REC_DIR);
        break;
    case UiHit::ToggleStream:
        toggle_streaming(app);
        break;
    case UiHit::EditStreamUrl: {
        std::wstring val = app->utf16(app->settings_.stream_url);
        if (airscreen::prompt_text(app->hwnd, L"Stream Server URL",
                                   L"Enter RTMP, RTMPS, or SRT server URL (e.g. rtmps://... or srt://...):", val)) {
            app->settings_.stream_url = app->utf8(val);
            airscreen::save_settings(app->settings_);
        }
        break;
    }
    case UiHit::EditStreamKey: {
        std::wstring val = app->utf16(app->settings_.stream_key);
        if (airscreen::prompt_text(app->hwnd, L"Stream Key",
                                   L"Enter stream key (optional for SRT; masked in UI and logs):", val)) {
            app->settings_.stream_key = app->utf8(val);
            airscreen::save_settings(app->settings_);
        }
        break;
    }
    case UiHit::StreamBitrate:
        app->settings_.stream_bitrate_kbps = std::clamp(hit.param, 500, 35000);
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::ToggleFullscreen:
        toggle_fullscreen(app);
        break;
    case UiHit::ToggleTopmost:
        handle_tray_cmd(app, IDM_TRAY_TOP);
        break;
    case UiHit::TogglePin:
        handle_tray_cmd(app, IDM_TRAY_PIN);
        break;
    case UiHit::ToggleStrictTrust:
        app->settings_.strict_trust = !app->settings_.strict_trust;
        app->receiver.set_strict_trust(app->settings_.strict_trust);
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::ToggleLaser:
        app->run(airscreen::Action::Laser);
        break;
    case UiHit::ToggleAnnotate:
        app->annotation.set_active(app->inst, !app->annotation.active());
        break;
    case UiHit::ToggleMagnifier:
        app->run(airscreen::Action::Zoom);
        break;
    case UiHit::ToggleSpotlight:
        app->run(airscreen::Action::Spotlight);
        break;
    case UiHit::OpenPanel:
        app->panel.toggle();
        break;
    case UiHit::OpenEditor:
        app->open_editor(false);
        break;
    case UiHit::OpenPreview:
        app->open_editor(true);
        break;
    case UiHit::SelectScene:
        app->go_live(hit.param);
        break;
    case UiHit::SelectTransition:
        app->settings_.transition_kind = std::clamp(hit.param, 0, 5);
        app->settings_.transition = app->settings_.transition_kind == 0 ? 1 : 0;
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::SelectCanvas:
        if (!app->recording) {
            app->settings_.canvas_h = hit.param;
            airscreen::save_settings(app->settings_);
            app->receiver.video().set_canvas(app->settings_.canvas_h);
        }
        break;
    case UiHit::RecFormat:
        app->settings_.rec_format = std::clamp(hit.param, 0, 1);
        airscreen::save_settings(app->settings_);
        apply_record_config(app);
        break;
    case UiHit::RecCodec:
        app->settings_.rec_codec = std::clamp(hit.param, 0, 1);
        airscreen::save_settings(app->settings_);
        apply_record_config(app);
        break;
    case UiHit::RecQuality:
        app->settings_.rec_quality = std::clamp(hit.param, 0, 3);
        airscreen::save_settings(app->settings_);
        apply_record_config(app);
        break;
    case UiHit::MixerMute: {
        auto id = (airscreen::MixerChannelId) std::clamp(hit.param, 0, 2);
        auto c = app->receiver.mixer().config(id);
        app->receiver.mixer().set_mute(id, !c.mute);
        if (id == airscreen::MixerChannelId::IPad) {
            app->receiver.audio().set_mute(!c.mute);
        }
        break;
    }
    case UiHit::MixerSolo: {
        auto id = (airscreen::MixerChannelId) std::clamp(hit.param, 0, 2);
        auto c = app->receiver.mixer().config(id);
        app->receiver.mixer().set_solo(id, !c.solo);
        break;
    }
    case UiHit::MixerVolDown:
    case UiHit::MixerVolUp: {
        auto id = (airscreen::MixerChannelId) std::clamp(hit.param, 0, 2);
        auto c = app->receiver.mixer().config(id);
        float delta = (hit.kind == UiHit::MixerVolUp) ? 0.1f : -0.1f;
        app->receiver.mixer().set_volume(id, c.volume + delta);
        break;
    }
    case UiHit::MixerGate: {
        auto id = (airscreen::MixerChannelId) std::clamp(hit.param, 0, 2);
        auto c = app->receiver.mixer().config(id);
        c.fx.gate_enabled = !c.fx.gate_enabled;
        app->receiver.mixer().set_effects(id, c.fx);
        break;
    }
    case UiHit::MixerComp: {
        auto id = (airscreen::MixerChannelId) std::clamp(hit.param, 0, 2);
        auto c = app->receiver.mixer().config(id);
        c.fx.compressor_enabled = !c.fx.compressor_enabled;
        app->receiver.mixer().set_effects(id, c.fx);
        break;
    }
    case UiHit::MixerLimiter: {
        auto id = (airscreen::MixerChannelId) std::clamp(hit.param, 0, 2);
        auto c = app->receiver.mixer().config(id);
        c.fx.limiter_enabled = !c.fx.limiter_enabled;
        app->receiver.mixer().set_effects(id, c.fx);
        break;
    }
    case UiHit::ToggleMic:
        toggle_mic(app);
        break;
    case UiHit::ToggleDesktopAudio:
        app->receiver.set_desktop_audio(!app->receiver.desktop_audio_running());
        app->settings_.desktop_audio = app->receiver.desktop_audio_running();
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::StopAllCaptures:
        if (app->streaming) {
            toggle_streaming(app);
        }
        if (app->recording) {
            toggle_recording(app);
        }
        if (app->receiver.video().computer_running()) {
            app->stop_computer();
        }
        if (app->receiver.desktop_audio_running()) {
            app->receiver.set_desktop_audio(false);
            app->settings_.desktop_audio = false;
        }
        if (app->settings_.mic_enabled) {
            app->settings_.mic_enabled = false;
            apply_mic(app);
        }
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::OpenLog:
        handle_tray_cmd(app, IDM_TRAY_LOG);
        break;
    case UiHit::OpenProfiles:
        ShellExecuteW(nullptr, L"open", airscreen::app_data_dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case UiHit::ThemeMode:
        app->settings_.theme_mode = std::clamp(hit.param, 0, 2);
        app->settings_.dark_mode = app->settings_.effective_dark_mode();
        airscreen::save_settings(app->settings_);
        set_dark_title(app->hwnd);
        if (app->dash_hwnd) {
            set_dark_title(app->dash_hwnd);
        }
        break;
    case UiHit::QualityProfile:
        app->receiver.set_quality_profile((airscreen::QualityProfile) std::clamp(hit.param, 0, 3));
        app->settings_.quality_profile = std::clamp(hit.param, 0, 3);
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::NetworkMode:
        app->receiver.set_network_mode((airscreen::NetworkMode) std::clamp(hit.param, 0, 2));
        app->settings_.network_mode = std::clamp(hit.param, 0, 2);
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::PowerMode:
        app->receiver.set_power_mode((airscreen::PowerMode) std::clamp(hit.param, 0, 2));
        app->settings_.power_mode = std::clamp(hit.param, 0, 2);
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::UpdateChannel:
        app->settings_.update_channel = std::clamp(hit.param, 0, 1);
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::UpdatePolicy:
        app->settings_.update_policy = std::clamp(hit.param, 0, 3);
        airscreen::save_settings(app->settings_);
        break;
    case UiHit::CheckUpdates:
        handle_tray_cmd(app, IDM_UPDATE_AUTO);
        break;
    case UiHit::InstallUpdate:
        require_update(app);
        return;
    case UiHit::FirewallRule:
        handle_tray_cmd(app, IDM_TRAY_FIREWALL);
        break;
    case UiHit::RefreshUsb: {
        auto diag = airscreen::UsbTransport::probe();
        app->receiver.devices().update_usb_devices(diag);
        break;
    }
    case UiHit::Minimize:
        ShowWindow(from_dashboard && app->dash_hwnd ? app->dash_hwnd : app->hwnd, SW_MINIMIZE);
        return;
    case UiHit::CloseApp:
        if (from_dashboard && app->dash_hwnd) {
            KillTimer(app->dash_hwnd, kTimerDash);
            ShowWindow(app->dash_hwnd, SW_HIDE);
            return;
        }
        DestroyWindow(app->hwnd);
        return;
    default:
        break;
    }
    refresh_dashboards(app);
}

LRESULT CALLBACK dash_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    App *app = g_app;
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        if (app) {
            paint_dashboard(app, hwnd, app->dash_shell, app->dash_hover, hdc, rc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO: {
        auto *mm = (MINMAXINFO *) lparam;
        mm->ptMinTrackSize.x = 760;
        mm->ptMinTrackSize.y = 520;
        return 0;
    }
    case WM_MOUSEMOVE:
        if (app) {
            POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            auto hov = app->dash_shell.hit_test(pt);
            if (hov != app->dash_hover) {
                app->dash_hover = hov;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (app && app->dash_hover.kind != airscreen::UiHit::None) {
            app->dash_hover = {};
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (app && LOWORD(lparam) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (app->dash_shell.cursor_hand(app->dash_shell.hit_test(pt))) {
                SetCursor(LoadCursor(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONUP:
        if (app) {
            POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            apply_hit(app, app->dash_shell.hit_test(pt), true);
        }
        return 0;
    case WM_TIMER:
        if (app && wparam == kTimerDash && IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
            app->receiver.mixer().decay_meters(0.2f);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CLOSE:
        // Hiding the Dashboard never interrupts mirroring, recording, or streaming.
        KillTimer(hwnd, kTimerDash);
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerDash);
        if (app) {
            app->dash_shell.shutdown();
            app->dash_hwnd = nullptr;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK video_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    HWND parent = GetParent(hwnd);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        SetFocus(parent);
        return MA_NOACTIVATE;
    case WM_NCHITTEST:
        // Without a title bar the picture itself is the handle: let the main window decide (drag, edges).
        if (frameless(g_app)) {
            return HTTRANSPARENT;
        }
        break;
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONUP: {
        POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        MapWindowPoints(hwnd, parent, &pt, 1);
        return SendMessageW(parent, msg, wparam, MAKELPARAM(pt.x, pt.y));
    }
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    App *app = g_app;
    switch (msg) {
    case WM_CREATE:
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        paint_idle(app, hdc, rc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (app) {
            layout_chrome(app);
            app->receiver.video().resize();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED: {
        RECT *sugg = (RECT *) lparam;
        SetWindowPos(hwnd, nullptr, sugg->left, sugg->top, sugg->right - sugg->left, sugg->bottom - sugg->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        if (app) {
            layout_chrome(app);
        }
        return 0;
    }
    case WM_NCCALCSIZE:
        if (wparam && frameless(app)) {
            // Keep the sizing frame on the sides and bottom (invisible on Windows 10 and 11) but give the caption's
            // height back to the picture.
            auto *p = (NCCALCSIZE_PARAMS *) lparam;
            LONG top = p->rgrc[0].top;
            DefWindowProcW(hwnd, msg, wparam, lparam);
            p->rgrc[0].top = top;
            if (IsZoomed(hwnd)) {
                // Maximized windows hang their frame off the screen; keep the top of the picture on it.
                UINT dpi = GetDpiForWindow(hwnd);
                p->rgrc[0].top += GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        if (frameless(app)) {
            LRESULT hit = DefWindowProcW(hwnd, msg, wparam, lparam);
            if (hit != HTCLIENT) {
                return hit; // the side and bottom sizing borders
            }
            POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ScreenToClient(hwnd, &pt);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int edge = MulDiv(6, (int) GetDpiForWindow(hwnd), 96);
            if (!IsZoomed(hwnd) && pt.y < edge) {
                return pt.x < edge * 2 ? HTTOPLEFT : pt.x >= rc.right - edge * 2 ? HTTOPRIGHT : HTTOP;
            }
            // Interactive controls on the dashboard stay clickable; empty header/background drags the window.
            if (!app->live() && app->shell.hit_test(pt).kind != airscreen::UiHit::None) {
                return HTCLIENT;
            }
            return HTCAPTION;
        }
        break;
    case WM_NCLBUTTONDBLCLK:
        if (frameless(app) && wparam == HTCAPTION) {
            toggle_fullscreen(app); // as a double-click on the picture always did
            return 0;
        }
        break;
    case WM_NCRBUTTONDOWN:
        if (frameless(app) && wparam == HTCAPTION) {
            return 0; // the settings menu comes on release, instead of the window menu
        }
        break;
    case WM_NCRBUTTONUP:
        if (frameless(app) && wparam == HTCAPTION) {
            POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            popup_settings_menu(app, pt, false);
            return 0;
        }
        break;
    case WM_GETMINMAXINFO: {
        auto *mm = (MINMAXINFO *) lparam;
        mm->ptMinTrackSize.x = 720;
        mm->ptMinTrackSize.y = 480;
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (app) {
            POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            auto hov = app->shell.hit_test(pt);
            if (hov != app->hover) {
                app->hover = hov;
                if (!app->live()) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (app && app->hover.kind != airscreen::UiHit::None) {
            app->hover = {};
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (app && !app->live() && LOWORD(lparam) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (app->shell.cursor_hand(app->shell.hit_test(pt))) {
                SetCursor(LoadCursor(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONUP:
        if (app && !app->live()) {
            POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            apply_hit(app, app->shell.hit_test(pt));
        }
        return 0;
    case WM_TIMER:
        if (!app) {
            return 0;
        }
        if (wparam == kTimerPin) {
            KillTimer(hwnd, kTimerPin);
            app->overlay_pin.clear();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wparam == kTimerDisconnect) {
            KillTimer(hwnd, kTimerDisconnect);
            ipad_ended(app);
        } else if (wparam == kTimerDrift && !app->live()) {
            // Power-efficient periodic refresh only when visible & on live-meter/telemetry pages.
            static unsigned tick = 0;
            app->receiver.mixer().decay_meters(0.1f);
            bool vis = IsWindowVisible(hwnd) && !IsIconic(hwnd);
            if (vis && (++tick % 5 == 0) &&
                (app->active_tab == airscreen::NavTab::Audio || app->active_tab == airscreen::NavTab::Home ||
                 app->active_tab == airscreen::NavTab::Streaming)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (wparam == kTimerRec) {
            if (app->recording && !app->receiver.recorder().active()) {
                app->receiver.recorder().stop();
                finish_recording(app, app->receiver.recorder().last_error());
            } else {
                update_title(app);
                // Every ten seconds: is there still room on the disk? Warn with a quarter of an hour left; with
                // about a minute left, stop and save the clip while it can still be finished properly.
                if (app->recording && ++app->rec_ticks % 20 == 0) {
                    std::wstring path = app->receiver.recorder().path();
                    std::wstring dir = path.substr(0, path.find_last_of(L'\\'));
                    uint64_t free = airscreen::free_bytes(dir);
                    uint64_t per_hour = airscreen::Recorder::bytes_per_hour(app->settings_.canvas_h);
                    if (free && free < (std::max)(per_hour / 60, (uint64_t) 300 * 1000 * 1000)) {
                        airscreen::append_log("recording stopped: the disk is nearly full");
                        app->receiver.recorder().stop();
                        finish_recording(app, app->receiver.recorder().last_error());
                        app->message = L"Recording stopped and saved: the disk was nearly full.";
                        MessageBoxW(app->dialog_owner(),
                                    L"The disk is nearly full, so the recording was stopped and saved before it ran "
                                    L"out of room.\n\nFree some space or choose another folder (Settings → Save "
                                    L"recordings in…) to record again.",
                                    L"AirScreen", MB_OK | MB_ICONWARNING);
                    } else if (free && free < per_hour / 4 && !app->disk_warned) {
                        app->disk_warned = true;
                        app->message = L"Disk almost full: about " + airscreen::format_duration(free, per_hour) +
                                       L" of recording left.";
                        tray_balloon(app, L"The disk is almost full",
                                     L"About " + airscreen::format_duration(free, per_hour) +
                                         L" of recording left. AirScreen saves the clip before it runs out.");
                        app->panel.refresh();
                    }
                }
            }
        } else if (wparam == kTimerClass) {
            countdown_tick(app);
        } else if (wparam == kTimerFade) {
            if (app->music.fade_step()) {
                KillTimer(hwnd, kTimerFade);
            }
        } else if (wparam == kTimerSave) {
            save_now(app);
        } else if (wparam == kTimerUpdate) {
            check_updates_now(app);
            SetTimer(hwnd, kTimerUpdate, kUpdateEveryMs, nullptr);
        } else if (wparam == kTimerAdvertise) {
            update_keep_awake(app); // catches every way on-air state can change, every few seconds
            app->receiver.keep_advertising();
            SetTimer(hwnd, kTimerAdvertise, kAdvertiseMs, nullptr);
            if (app->update_pending) {
                require_update(app); // a required update found mid-lesson, now that the lesson may be over
                return 0;
            }
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        if (app && !app->live()) {
            POINT pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            auto hit = app->shell.hit_test(pt);
            if (hit.kind == airscreen::UiHit::Rename) {
                do_rename(app);
                return 0;
            }
            if (hit.kind != airscreen::UiHit::None) {
                return 0;
            }
        }
        toggle_fullscreen(app);
        return 0;
    case WM_RBUTTONUP:
        if (app) {
            POINT pt = {};
            GetCursorPos(&pt);
            popup_settings_menu(app, pt, false);
        }
        return 0;
    case WM_KEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (wparam == VK_F11) {
            toggle_fullscreen(app);
        } else if (wparam == VK_F2) {
            do_rename(app);
        } else if (wparam == 'R' && ctrl && shift) {
            toggle_pause(app);
        } else if (wparam == VK_F9 || (wparam == 'R' && ctrl)) {
            toggle_recording(app);
        } else if (wparam == 'M' && ctrl) {
            toggle_mic(app);
        } else if (wparam == 'T' && ctrl) {
            app->panel.toggle();
        } else if (wparam == 'D' && ctrl) {
            open_dashboard_window(app);
        } else if (wparam == 'L' && ctrl) {
            app->run(airscreen::Action::Laser);
        } else if (wparam >= '1' && wparam <= '9' && !ctrl) {
            app->go_live((int) (wparam - '1'));
        } else if (wparam >= VK_NUMPAD1 && wparam <= VK_NUMPAD9) {
            app->go_live((int) (wparam - VK_NUMPAD1));
        } else if (wparam == VK_ESCAPE && app->fullscreen) {
            set_fullscreen(app, false);
        } else if (wparam == VK_ESCAPE && app->studio_open) {
            close_studio(app);
        }
        return 0;
    }
    case WM_HOTKEY:
        if (app && wparam >= 1 && wparam <= app->hotkeys.size()) {
            app->run(app->hotkeys[wparam - 1].action);
        }
        return 0;
    case WM_AIR_EVENT: {
        auto ev = (airscreen::UiEvent) wparam;
        auto *s = (std::string *) lparam;
        std::string msg = s ? *s : "";
        delete s;
        switch (ev) {
        case airscreen::UiEvent::Connected:
            KillTimer(hwnd, kTimerDisconnect);
            set_boost(true);
            app->connected = true;
            app->overlay_pin.clear(); // the device is back: the PIN was typed
            KillTimer(hwnd, kTimerPin);
            app->overlay_status = L"Connected";
            if (!msg.empty()) {
                app->overlay_status = L"Connected: " + app->utf16(msg);
            }
            update_title(app);
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case airscreen::UiEvent::VideoReady:
            KillTimer(hwnd, kTimerDisconnect);
            app->connected = true;
            app->mirroring = true;
            show_video_surface(app);
            if (app->settings_.panel_auto & 1) {
                app->panel.show(false);
            }
            break;
        case airscreen::UiEvent::Disconnected:
            SetTimer(hwnd, kTimerDisconnect, kDisconnectMs, nullptr);
            break;
        case airscreen::UiEvent::Pin:
            app->overlay_pin = app->utf16(msg);
            SetTimer(hwnd, kTimerPin, kPinMs, nullptr);
            // The PIN is useless unless it's seen: bring the window up, even from the tray.
            if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
                ShowWindow(hwnd, SW_RESTORE);
            }
            SetForegroundWindow(hwnd);
            FlashWindow(hwnd, TRUE);
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case airscreen::UiEvent::Log:
            app->overlay_detail = app->utf16(msg);
            break;
        case airscreen::UiEvent::RecordingStopped:
            finish_recording(app, msg);
            break;
        case airscreen::UiEvent::ComputerReady:
            if (app->receiver.video().computer_live()) {
                show_video_surface(app);
                if (app->settings_.panel_auto & 1) {
                    app->panel.show(false);
                }
            }
            break;
        case airscreen::UiEvent::ComputerClosed:
            if (app->receiver.video().computer_running()) {
                airscreen::append_log("computer capture ended: the window closed or the display went away");
                computer_ended(app, L"The shared " + std::wstring(app->computer_name.empty() ? L"screen" : L"window") +
                                        L" closed, so the computer screen stopped.");
            }
            break;
        case airscreen::UiEvent::UsbChanged:
            if (!app->live()) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case airscreen::UiEvent::DeviceBlocked:
            tray_balloon(app, L"Device blocked", L"Rejected unauthorized connection from " + app->utf16(msg));
            if (!app->live()) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case airscreen::UiEvent::VideoSize:
        case airscreen::UiEvent::ClientName:
            if (ev == airscreen::UiEvent::ClientName && !msg.empty()) {
                app->overlay_status = L"Connected: " + app->utf16(msg);
                update_title(app);
            }
            break;
        }
        app->panel.refresh();
        return 0;
    }
    case WM_AIR_UPDATE: {
        std::unique_ptr<std::wstring> payload((std::wstring *) lparam);
        if (!app || !payload) {
            return 0;
        }
        size_t nl = payload->find(L'\n');
        std::wstring version = payload->substr(0, nl);
        std::wstring rest = nl == std::wstring::npos ? std::wstring() : payload->substr(nl + 1);
        size_t nl2 = rest.find(L'\n');
        app->update_url = rest.substr(0, nl2);
        app->update_notes = nl2 == std::wstring::npos ? std::wstring() : rest.substr(nl2 + 1);
        app->update_version = version;
        app->settings_.update_seen = app->utf8(version);
        airscreen::save_settings(app->settings_);
        InvalidateRect(hwnd, nullptr, FALSE);
        if (std::string(AIRSCREEN_VERSION).rfind("0.0.0", 0) == 0) {
            return 0;
        }
        app->required_version = app->utf8(version);
        if (app->settings_.update_policy == (int) airscreen::UpdatePolicy::NotifyOnly) {
            app->balloon_update = true;
            tray_balloon(app, L"AirScreen " + version + L" is available", L"Open Settings → Updates to install.");
        } else if (app->settings_.update_policy != (int) airscreen::UpdatePolicy::Manual) {
            require_update(app);
        }
        return 0;
    }
    case MM_MCINOTIFY:
        if (app) {
            app->music.on_notify(wparam); // the background music reached its end: loop
        }
        return 0;
    case WM_AIR_RECOVERED: {
        std::unique_ptr<std::vector<std::wstring>> saved((std::vector<std::wstring> *) lparam);
        if (app && saved && !saved->empty()) {
            std::wstring first = saved->front().substr(saved->front().find_last_of(L'\\') + 1);
            std::wstring text = saved->size() == 1
                                    ? first
                                    : first + L" and " + std::to_wstring(saved->size() - 1) + L" more";
            tray_balloon(app, L"Recovered a clip that was cut short", text + L" is in your recordings folder.");
            airscreen::append_log("recovered unfinished clips after an earlier crash");
        }
        return 0;
    }
    case WM_POWERBROADCAST:
        if (app && wparam == PBT_APMRESUMEAUTOMATIC) {
            // Back from sleep: the network comes up with the PC, often on a new address. Check again soon
            // rather than waiting for the next tick.
            SetTimer(hwnd, kTimerAdvertise, 1500, nullptr); // the tick puts the interval back to normal
        }
        return TRUE;
    case WM_TRAY:
        if (LOWORD(lparam) == NIN_BALLOONUSERCLICK) {
            if (app && app->balloon_update) {
                open_update_page(app);
            }
            return 0;
        }
        if (LOWORD(lparam) == WM_RBUTTONUP || LOWORD(lparam) == WM_CONTEXTMENU) {
            show_tray_menu(app);
        } else if (LOWORD(lparam) == WM_LBUTTONDBLCLK || LOWORD(lparam) == WM_LBUTTONUP) {
            ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        return 0;
    case WM_COMMAND:
        handle_tray_cmd(app, LOWORD(wparam));
        return 0;
    case WM_DESTROY: {
        if (app->fullscreen) {
            set_fullscreen(app, false);
        }
        WINDOWPLACEMENT wp = {sizeof(wp)};
        if (GetWindowPlacement(hwnd, &wp)) {
            RECT r = wp.rcNormalPosition;
            app->settings_.win_x = r.left;
            app->settings_.win_y = r.top;
            app->settings_.win_w = r.right - r.left;
            app->settings_.win_h = r.bottom - r.top;
            airscreen::save_settings(app->settings_);
        }
        save_now(app);
        app->editor.close();
        if (app->dash_hwnd) {
            DestroyWindow(app->dash_hwnd);
            app->dash_hwnd = nullptr;
        }
        app->laser.destroy();
        app->annotation.destroy();
        app->magnifier.destroy();
        app->spotlight.destroy();
        app->music.stop();
        if (app->streaming) {
            app->receiver.video().set_canvas_sink(nullptr);
            app->streamer.stop();
            app->streaming = false;
        }
        KillTimer(hwnd, kTimerClass);
        KillTimer(hwnd, kTimerFade);
        app->panel.destroy();
        for (int i = 0; i < app->registered_hotkeys; ++i) {
            UnregisterHotKey(hwnd, i + 1);
        }
        if (app->recording) {
            app->receiver.recorder().stop(); // finalize the clip before the window goes away
            app->recording = false;
        }
        app->receiver.video().stop_computer();
        KillTimer(hwnd, kTimerRec);
        KillTimer(hwnd, kTimerDrift);
        KillTimer(hwnd, kTimerDisconnect);
        KillTimer(hwnd, kTimerSave);
        Shell_NotifyIconW(NIM_DELETE, &app->nid);
        HICON shell32 = app->shell.icon32();
        HICON shell16 = app->shell.icon16();
        if (app->icon_sm && app->icon_sm != app->icon && app->icon_sm != shell16) {
            DestroyIcon(app->icon_sm);
        }
        app->icon_sm = nullptr;
        if (app->icon && app->icon != shell32) {
            DestroyIcon(app->icon);
        }
        app->icon = nullptr;
        app->receiver.stop();
        app->shell.shutdown();
        PostQuitMessage(0);
        return 0;
    }
    }
    if (msg == g_taskbar_created && app) {
        Shell_NotifyIconW(NIM_ADD, &app->nid);
        Shell_NotifyIconW(NIM_SETVERSION, &app->nid);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep) {
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1) != 0) {
        return EXCEPTION_EXECUTE_HANDLER;
    }
    char buf[160];
    snprintf(buf, sizeof(buf), "CRASH code=0x%08X addr=%p",
             (unsigned) ep->ExceptionRecord->ExceptionCode,
             ep->ExceptionRecord->ExceptionAddress);
    airscreen::append_log(buf);

    std::wstring dump = airscreen::app_data_dir() + L"\\crash.dmp";
    HANDLE file = CreateFileW(dump.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION info = {};
        info.ThreadId = GetCurrentThreadId();
        info.ExceptionPointers = ep;
        info.ClientPointers = FALSE;
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpWithDataSegs, &info, nullptr,
                          nullptr);
        CloseHandle(file);
        airscreen::append_log("wrote crash.dmp");
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

// Failures that never reach the unhandled-exception filter: std::terminate (an exception escaping a thread),
// abort(), a pure virtual call, and a bad argument to the C runtime. Each is turned into a real exception so the
// filter above logs it and writes crash.dmp, instead of the app vanishing without a trace.
[[noreturn]] void fail_fast(const char *why) {
    char buf[128];
    snprintf(buf, sizeof(buf), "fatal: %s", why);
    airscreen::append_log(buf);
    RaiseException(0xE0A1A001u, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    TerminateProcess(GetCurrentProcess(), 3);
    for (;;) {
    }
}

void install_fatal_handlers() {
    std::set_terminate([] { fail_fast("std::terminate (an unhandled C++ exception)"); });
    _set_purecall_handler([] { fail_fast("pure virtual call"); });
    _set_invalid_parameter_handler([](const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) {
        fail_fast("invalid parameter passed to the C runtime");
    });
    signal(SIGABRT, [](int) { fail_fast("abort()"); });
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
}

bool activate_existing() {
    HWND w = FindWindowW(L"AirScreenWindow", nullptr);
    if (!w) {
        return false;
    }
    ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
    return true;
}

// The teaching profile in use, or the sample scenes the first time (seeded with any text typed into the old
// fixed scenes). True when the samples were just created.
bool load_teaching(App *app) {
    std::wstring name = app->utf16(app->settings_.profile);
    if (name.empty()) {
        name = L"General Presentation";
    }
    std::string err;
    bool fresh = false;
    if (!airscreen::load_profile(name, app->profile_, &err)) {
        if (airscreen::profile_exists(name)) {
            // Keep the unreadable file for a look later; teaching goes on with the samples.
            airscreen::append_log(("profile unreadable (" + err + "); starting from the sample scenes").c_str());
            airscreen::set_aside_profile(name);
            app->message = L"The scenes file couldn't be read (kept as .unreadable); using the sample scenes.";
        } else {
            fresh = true;
        }
        app->profile_ = airscreen::default_profile(name, app->settings_);
        if (!airscreen::save_profile(app->profile_, &err)) {
            airscreen::append_log(("profile save failed: " + err).c_str());
        }
    }
    app->settings_.profile = app->utf8(app->profile_.name);
    app->live_ = app->profile_.default_index();
    app->live_scene_ = app->profile_.scenes[(size_t) app->live_];
    return fresh;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdline, int show) {
    SetUnhandledExceptionFilter(crash_filter);
    install_fatal_handlers();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HANDLE instance = CreateMutexW(nullptr, TRUE, L"Local\\AirScreen.Receiver.1");
    if (instance && GetLastError() == ERROR_ALREADY_EXISTS) {
        activate_existing();
        CloseHandle(instance);
        return 0;
    }

    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES | ICC_BAR_CLASSES |
                                                 ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_HOTKEY_CLASS};
    InitCommonControlsEx(&icc);

    ULONG_PTR gdip = airscreen::gdiplus_startup();
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    (void) hr;
    airscreen::rotate_log();
    airscreen::append_log("AirScreen " AIRSCREEN_VERSION " starting");
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    bool start_in_tray = wcsstr(cmdline, L"--tray") != nullptr;
    bool teach = wcsstr(cmdline, L"--teach") != nullptr;

    App app;
    g_app = &app;
    app.inst = inst;
    app.settings_ = airscreen::load_settings();
    bool first_run = load_teaching(&app);
    app.shell.startup();

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    if (FAILED(LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_LARGE, &app.icon)) || !app.icon) {
        app.icon = app.shell.icon32();
    }
    if (FAILED(LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &app.icon_sm)) || !app.icon_sm) {
        app.icon_sm = app.shell.icon16() ? app.shell.icon16() : app.icon;
    }
    wc.hIcon = app.icon;
    wc.hIconSm = app.icon_sm;
    wc.hbrBackground = (HBRUSH) GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"AirScreenWindow";
    if (!RegisterClassExW(&wc)) {
        airscreen::append_log("RegisterClassEx failed");
        MessageBoxW(nullptr, L"Could not register the AirScreen window class.", L"AirScreen", MB_OK | MB_ICONERROR);
        return 1;
    }

    WNDCLASSEXW vc = wc;
    vc.style = CS_DBLCLKS;
    vc.lpfnWndProc = video_proc;
    vc.lpszClassName = L"AirScreenVideo";
    vc.hIcon = nullptr;
    if (!RegisterClassExW(&vc)) {
        airscreen::append_log("RegisterClassEx video failed");
        return 1;
    }

    app.hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"AirScreen",
                               WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1100, 720,
                               nullptr, nullptr, inst, nullptr);
    if (!app.hwnd) {
        airscreen::append_log("CreateWindowEx failed");
        MessageBoxW(nullptr, L"Could not create the AirScreen window.", L"AirScreen", MB_OK | MB_ICONERROR);
        return 1;
    }
    app.video_hwnd = CreateWindowExW(0, L"AirScreenVideo", L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, app.hwnd,
                                     nullptr, inst, nullptr);
    RECT saved = {app.settings_.win_x, app.settings_.win_y, app.settings_.win_x + app.settings_.win_w,
                  app.settings_.win_y + app.settings_.win_h};
    if (app.settings_.win_w > 0 && app.settings_.win_h > 0 && MonitorFromRect(&saved, MONITOR_DEFAULTTONULL)) {
        WINDOWPLACEMENT wp = {sizeof(wp)};
        GetWindowPlacement(app.hwnd, &wp);
        wp.rcNormalPosition = airscreen::visible_rect(saved, 720, 480);
        wp.showCmd = SW_HIDE;
        SetWindowPlacement(app.hwnd, &wp);
    }
    set_dark_title(app.hwnd);
    apply_topmost(app.hwnd, app.settings_.always_on_top);
    update_title(&app);
    layout_chrome(&app);

    (void) show;
    if (!start_in_tray) {
        ShowWindow(app.hwnd, SW_SHOWNORMAL);
        UpdateWindow(app.hwnd);
        SetForegroundWindow(app.hwnd);
    }

    app.nid.cbSize = sizeof(app.nid);
    app.nid.hWnd = app.hwnd;
    app.nid.uID = kTrayId;
    app.nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    app.nid.uCallbackMessage = WM_TRAY;
    app.nid.hIcon = app.icon_sm ? app.icon_sm : app.icon;
    wcscpy_s(app.nid.szTip, L"AirScreen");
    Shell_NotifyIconW(NIM_ADD, &app.nid);
    app.nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &app.nid);
    SetTimer(app.hwnd, kTimerDrift, 50, nullptr); // 20 fps: enough for the slow AirPlay rings and drift

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#ifdef PROCESS_POWER_THROTTLING_CURRENT_VERSION
    PROCESS_POWER_THROTTLING_STATE pt = {};
    pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    pt.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof(pt));
#endif

    // Let the first paint land before the receiver starts, but bounded: the idle animation keeps the queue
    // from ever running dry, so draining it until empty would never get to starting AirPlay.
    MSG pump;
    ULONGLONG pump_until = GetTickCount64() + 250;
    while (GetTickCount64() < pump_until && PeekMessageW(&pump, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&pump);
        DispatchMessageW(&pump);
    }

    auto ui = [&app](airscreen::UiEvent ev, const std::string &msg) { app.post_ui(ev, msg); };
    ntp_global_init();
    app.overlay_status = L"Starting AirPlay…";
    InvalidateRect(app.hwnd, nullptr, FALSE);
    if (!app.receiver.start(app.video_hwnd, app.settings_, ui)) {
        app.start_failed = true;
        app.overlay_status = L"Could not start. Check the log from Settings";
        InvalidateRect(app.hwnd, nullptr, FALSE);
        MessageBoxW(app.hwnd,
                    L"Could not start the AirPlay receiver.\n\nAllow AirScreen through the firewall (tray menu) and check %APPDATA%\\AirScreen\\airscreen.log",
                    L"AirScreen", MB_OK | MB_ICONERROR);
    } else {
        app.overlay_status = L"Ready to connect";
        // The advertisement can stop on its own (a socket error, a new address after the network changes or the
        // PC sleeps); without it the iPhone no longer lists this PC although everything else is running.
        SetTimer(app.hwnd, kTimerAdvertise, kAdvertiseMs, nullptr);
        if (app.settings_.update_policy != (int) airscreen::UpdatePolicy::Manual) {
            SetTimer(app.hwnd, kTimerUpdate, kUpdateFirstMs, nullptr);
        }
        apply_video_fill(&app);
        apply_mic(&app);
        apply_record_config(&app);
        app.integrations = airscreen::Streamer::probe_integrations();
        auto &video = app.receiver.video();
        video.set_computer_events([&app] { app.post_ui(airscreen::UiEvent::ComputerReady, {}); },
                                  [&app] { app.post_ui(airscreen::UiEvent::ComputerClosed, {}); });
        video.set_canvas(app.settings_.canvas_h);
        video.set_scene(app.live_scene_, 0);
        // Sharing one window through "Computer…": the laser is painted into that picture too.
        app.laser.set_listener([&video](const airscreen::LaserState &s) { video.set_laser(s); });
        InvalidateRect(app.hwnd, nullptr, FALSE);
    }

    // The teaching controls: made once, shown and hidden from then on.
    app.panel.create(inst, &app);
    register_hotkeys(&app);
    app.magnifier.set_style(app.settings_.zoom_pct, app.settings_.zoom_size);
    app.spotlight.set_dim(app.settings_.spot_dim);

    // Clips a crash or power cut left half-finished (".mp4.part") are turned into playable MP4s, in the folder
    // in use and in the default one, in the background. Nothing is recording yet, so nothing is touched mid-write.
    {
        std::vector<std::wstring> dirs = {airscreen::recordings_folder(app.settings_)};
        airscreen::Settings plain;
        std::wstring def = airscreen::recordings_folder(plain);
        if (_wcsicmp(def.c_str(), dirs[0].c_str()) != 0) {
            dirs.push_back(def);
        }
        HWND hw = app.hwnd;
        try {
            std::thread([hw, dirs] {
                std::vector<std::wstring> all;
                for (const auto &d : dirs) {
                    auto v = airscreen::Recorder::recover_unfinished(d);
                    all.insert(all.end(), v.begin(), v.end());
                }
                if (!all.empty()) {
                    auto *p = new std::vector<std::wstring>(std::move(all));
                    if (!PostMessageW(hw, WM_AIR_RECOVERED, 0, (LPARAM) p)) {
                        delete p;
                    }
                }
            }).detach();
        } catch (...) {
            airscreen::append_log("could not start the clip recovery thread");
        }
    }
    if (teach || app.settings_.teach_mode || first_run) {
        app.panel.show(false);
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (local_shortcut(&app, msg)) {
            continue;
        }
        // Shortcuts work whichever of our windows (main, video surface) has focus.
        if (msg.message == WM_KEYDOWN && msg.hwnd != app.hwnd && app.hwnd && IsChild(app.hwnd, msg.hwnd)) {
            msg.hwnd = app.hwnd;
        }
        if (app.editor.translate(msg)) {
            continue; // undo, redo, paste a picture
        }
        if (app.editor.is_open() && IsDialogMessageW(app.editor.hwnd(), &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    airscreen::gdiplus_shutdown(gdip);
    set_boost(false);
    if (instance) {
        CloseHandle(instance);
    }
    return 0;
}
