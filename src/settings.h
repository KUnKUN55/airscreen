#pragma once

#include <string>
#include <cstdint>

namespace airscreen {

struct Settings {
    static constexpr int kCurrentSchemaVersion = 2;
    int schema_version = kCurrentSchemaVersion;

    std::string name = "AirScreen";
    bool always_on_top = false;
    bool require_pin = false;
    bool fill_screen = true;
    bool dark_mode = false;
    int theme_mode = 2; // 0 Light, 1 Dark, 2 System
    int pin = 0;        // 0 = random each time UxPlay assigns
    int width = 1920;
    int height = 1080;
    int refresh_hz = 60;
    int max_fps = 60;
    bool high_quality = true; // advertise a 4K display and accept HEVC, so iOS mirrors at native sharpness
    bool smooth = false;      // present on vsync with a tiny buffer instead of the instant the frame decodes
    bool mic_enabled = false; // mix a microphone into recorded clips
    std::string mic_device;   // WASAPI endpoint id (UTF-8); empty = Windows default recording device
    int mic_gain_pct = 100;
    bool desktop_audio = false;   // WASAPI desktop loopback into recording/streaming mix
    std::string audio_out_device; // WASAPI playback endpoint id (UTF-8); empty = Windows default

    // Quality, Network, Connection & Resource Management (v2)
    int quality_profile = 2;   // 0 Performance, 1 Balanced, 2 HighQuality, 3 MaximumQuality
    int network_mode = 1;      // 0 StableQuality, 1 AdaptiveQuality, 2 LowLatency
    int power_mode = 1;        // 0 Performance, 1 Balanced, 2 Efficiency
    int connection_policy = 0; // 0 Auto, 1 UsbPreferred, 2 WirelessPreferred
    bool strict_trust = false; // Require explicit trust for AirPlay devices
    bool advanced_workspace = false;

    // Studio: the 16:9 canvas the window shows and clips record.
    int canvas_h = 1440; // 1080, 1440 or 2160
    // The fixed scenes of earlier versions. Only read, to seed the first teaching profile with what was typed.
    bool framed = true;
    int background = 0;
    std::string background_image;
    std::string scene_text[6] = {"เริ่มในอีกสักครู่", "", "พักสักครู่", "เดี๋ยวกลับมาต่อ", "ขอบคุณที่รับชม", ""};
    bool screen_caption = false;
    std::string screen_text[2] = {"", ""};
    int win_x = 0, win_y = 0, win_w = 0, win_h = 0; // 0 size = default placement

    // Teaching studio
    std::string profile = "General Presentation"; // scenes in use (UTF-8 profile name)
    int panel_auto = 1;        // open the control panel by itself: 1 when sharing starts, 2 when recording starts
    bool teach_mode = false;   // open the control panel when AirScreen starts
    bool panel_topmost = true; // keep the control panel above other windows
    bool panel_compact = false;
    int panel_x = 0, panel_y = 0, panel_w = 0, panel_h = 0;
    int editor_x = 0, editor_y = 0, editor_w = 0, editor_h = 0;
    bool hide_controls = true; // keep AirScreen's control windows out of screen captures
    int apply_mode = 0;        // editing the scene on air: 0 shows changes at once, 1 waits for Apply
    int transition = 0;        // legacy switching scenes: 0 cross-fade, 1 cut
    int transition_kind = 1;   // 0 Cut, 1 Crossfade, 2 FadeBlack, 3 SlideLeft, 4 SlideRight, 5 Zoom
    int transition_ms = 450;   // custom transition duration (100..2000 ms)
    bool capture_cursor = true;
    int capture_fps = 30;          // computer screen frame cap: 30 or 60
    std::string last_source;       // "display:2" or "window:<title>": offered first next time
    std::string quick = "ipad,computer,both,text"; // control panel quick buttons, by action name
    bool hotkeys = false;          // shortcuts that work while other apps are in front
    std::string hotkey_map;        // "action:mods:vk,..."; empty = the defaults
    int laser_color = 0;           // laser pointer: 0 red, 1 green, 2 blue, 3 yellow
    int laser_size = 1;            // 0 small, 1 medium, 2 large
    bool check_updates = true;     // ask GitHub now and then whether a newer AirScreen is out
    int update_channel = 0;        // 0 Stable, 1 Preview
    int update_policy = 1;         // 0 AutoDownload, 1 NotifyBeforeDownload, 2 NotifyOnly, 3 Manual
    bool title_bar = false;        // the main window's Windows title bar; off so a shared window shows only the picture
    std::string update_seen;       // the newest version already announced, so each one is announced once

    // Recording: where clips go, format, codec, preset, and naming.
    std::string rec_dir;           // UTF-8 folder; empty = Videos\AirScreen
    bool rec_ask = true;           // ask for a name (and show the free space) before every recording
    std::string rec_topic;         // the lesson topic typed last time, offered again
    int rec_format = 0;            // 0 MP4, 1 MKV
    int rec_codec = 0;             // 0 H.264, 1 HEVC
    int rec_audio_codec = 0;       // 0 AAC, 1 PCM (MKV)
    int rec_quality = 2;           // 0 Low, 1 Standard, 2 High, 3 VeryHigh, 4 Custom
    int rec_bitrate_kbps = 0;      // 0 = auto from preset
    int rec_fps = 60;              // 30 or 60
    std::string rec_encoder = "auto"; // "auto", "h264_nvenc", "h264_qsv", "h264_amf", "libx264", etc.

    // Streaming (RTMP / RTMPS / SRT)
    std::string stream_url;        // e.g. rtmps://a.rtmps.youtube.com/live2 or srt://host:port
    std::string stream_key;
    int stream_bitrate_kbps = 6000;
    int stream_audio_kbps = 160;
    int stream_keyint_sec = 2;

    // Classroom tools
    std::string countdown_label = "ทำแบบฝึกหัด"; // shown before the time left
    int countdown_secs = 180;
    int countdown_pos = 0;         // 0 top right, 1 top left, 2 bottom right, 3 bottom left, 4 bottom centre
    bool countdown_sound = true;   // a chime when time is up
    int zoom_pct = 200;            // magnifier: 150..400
    int zoom_size = 1;             // lens: 0 small, 1 medium, 2 large
    int spot_dim = 70;             // spotlight: how dark the rest of the screen goes, percent

    bool effective_dark_mode() const;
};

std::wstring app_data_dir();
std::string app_data_dir_utf8();
std::string settings_path();
std::string keyfile_path();
std::string log_path();

Settings load_settings(const std::string &override_path = {});
bool save_settings(const Settings &s, const std::string &override_path = {});
void append_log(const char *msg);
void rotate_log();

bool start_with_windows();
void set_start_with_windows(bool on);
bool system_uses_dark_theme();

std::string find_mac_address();
std::string random_mac_address();

bool ensure_firewall_rule();

// Path & file safety helpers (prevent path traversal and reserved Windows device names).
bool is_safe_file_path(const std::wstring &path);
bool is_safe_media_extension(const std::wstring &path);

} // namespace airscreen
