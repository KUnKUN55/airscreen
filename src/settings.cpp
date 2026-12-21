#include "settings.h"
#include "diagnostics.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <string>
#include <fstream>
#include <random>
#include <cstdio>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

namespace airscreen {
namespace {

std::string wide_to_utf8(const std::wstring &w) {
    if (w.empty()) {
        return {};
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int) w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int) w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring utf8_to_wide(const std::string &s) {
    if (s.empty()) {
        return {};
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int) s.size(), w.data(), n);
    return w;
}

std::string trim(std::string s) {
    auto notspace = [](unsigned char c) { return !isspace(c); };
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), notspace));
    s.erase(std::find_if(s.rbegin(), s.rend(), notspace).base(), s.end());
    return s;
}

bool is_reserved_win_name(const std::wstring &stem_upper) {
    static const wchar_t *kReserved[] = {
        L"CON",  L"PRN",  L"AUX",  L"NUL",  L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7",
        L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9",
    };
    for (const wchar_t *r : kReserved) {
        if (stem_upper == r) {
            return true;
        }
    }
    return false;
}

} // namespace

bool system_uses_dark_theme() {
    DWORD val = 1;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return val == 0;
    }
    return false;
}

bool Settings::effective_dark_mode() const {
    if (theme_mode == 0) {
        return false;
    }
    if (theme_mode == 1) {
        return true;
    }
    return system_uses_dark_theme();
}

std::wstring app_data_dir() {
    wchar_t path[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, path))) {
        return L".";
    }
    std::wstring dir = std::wstring(path) + L"\\AirScreen";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

std::string app_data_dir_utf8() {
    return wide_to_utf8(app_data_dir());
}

std::string settings_path() {
    return app_data_dir_utf8() + "\\settings.ini";
}

std::string keyfile_path() {
    return app_data_dir_utf8() + "\\airplay.key";
}

std::string log_path() {
    return app_data_dir_utf8() + "\\airscreen.log";
}

void rotate_log() {
    Diagnostics::instance().rotate_log_file();
}

const wchar_t *kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool start_with_windows() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"AirScreen", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) ==
           ERROR_SUCCESS;
}

void set_start_with_windows(bool on) {
    if (!on) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, L"AirScreen");
        return;
    }
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --tray";
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, L"AirScreen", REG_SZ, cmd.c_str(),
                    (DWORD) ((cmd.size() + 1) * sizeof(wchar_t)));
}

void append_log(const char *msg) {
    Diagnostics::instance().log_raw(msg, true);
}

Settings load_settings(const std::string &override_path) {
    Settings s;
    std::string path = override_path.empty() ? settings_path() : override_path;
    std::ifstream in(path);
    if (!in && override_path.empty()) {
        // Safe fallback to backup if primary file is missing/corrupt
        in.open(path + ".bak");
    }
    int loaded_schema = 1;
    bool has_theme_mode = false;
    bool has_transition_kind = false;

    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line[0] == '[') {
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));
        if (key == "SchemaVersion") {
            loaded_schema = atoi(val.c_str());
        } else if (key == "Name" && !val.empty()) {
            s.name = val;
        } else if (key == "AlwaysOnTop") {
            s.always_on_top = (val == "1" || val == "true");
        } else if (key == "RequirePin") {
            s.require_pin = (val == "1" || val == "true");
        } else if (key == "FillScreen") {
            s.fill_screen = (val == "1" || val == "true");
        } else if (key == "DarkMode") {
            s.dark_mode = (val == "1" || val == "true");
        } else if (key == "ThemeMode") {
            int v = atoi(val.c_str());
            s.theme_mode = std::clamp(v, 0, 2);
            has_theme_mode = true;
        } else if (key == "Width") {
            s.width = atoi(val.c_str()) > 0 ? atoi(val.c_str()) : s.width;
        } else if (key == "Height") {
            s.height = atoi(val.c_str()) > 0 ? atoi(val.c_str()) : s.height;
        } else if (key == "MaxFps") {
            s.max_fps = atoi(val.c_str()) > 0 ? atoi(val.c_str()) : s.max_fps;
        } else if (key == "HighQuality") {
            s.high_quality = (val == "1" || val == "true");
        } else if (key == "Smooth") {
            s.smooth = (val == "1" || val == "true");
        } else if (key == "MicEnabled") {
            s.mic_enabled = (val == "1" || val == "true");
        } else if (key == "MicDevice") {
            s.mic_device = val;
        } else if (key == "DesktopAudio") {
            s.desktop_audio = (val == "1" || val == "true");
        } else if (key == "AudioOutDevice") {
            s.audio_out_device = val;
        } else if (key == "QualityProfile") {
            s.quality_profile = std::clamp(atoi(val.c_str()), 0, 3);
        } else if (key == "NetworkMode") {
            s.network_mode = std::clamp(atoi(val.c_str()), 0, 2);
        } else if (key == "PowerMode") {
            s.power_mode = std::clamp(atoi(val.c_str()), 0, 2);
        } else if (key == "ConnectionPolicy") {
            s.connection_policy = std::clamp(atoi(val.c_str()), 0, 2);
        } else if (key == "StrictTrust") {
            s.strict_trust = (val == "1" || val == "true");
        } else if (key == "AdvancedWorkspace") {
            s.advanced_workspace = (val == "1" || val == "true");
        } else if (key == "CanvasHeight") {
            int v = atoi(val.c_str());
            s.canvas_h = (v == 1080 || v == 1440 || v == 2160) ? v : s.canvas_h;
        } else if (key == "Framed") {
            s.framed = (val == "1" || val == "true");
        } else if (key == "ScreenCaption") {
            s.screen_caption = (val == "1" || val == "true");
        } else if (key == "ScreenText0") {
            s.screen_text[0] = val;
        } else if (key == "ScreenText1") {
            s.screen_text[1] = val;
        } else if (key == "Background") {
            int v = atoi(val.c_str());
            s.background = (v >= 0 && v <= 2) ? v : 0;
        } else if (key == "BackgroundImage") {
            s.background_image = val;
        } else if (key.size() == 10 && key.compare(0, 9, "SceneText") == 0 && key[9] >= '0' && key[9] <= '5') {
            s.scene_text[key[9] - '0'] = val;
        } else if (key == "MicGain") {
            int g = atoi(val.c_str());
            s.mic_gain_pct = g > 0 && g <= 400 ? g : s.mic_gain_pct;
        } else if (key == "Window") {
            sscanf(val.c_str(), "%d,%d,%d,%d", &s.win_x, &s.win_y, &s.win_w, &s.win_h);
        } else if (key == "Profile" && !val.empty()) {
            s.profile = val;
        } else if (key == "PanelAuto") {
            s.panel_auto = atoi(val.c_str()) & 3;
        } else if (key == "TeachMode") {
            s.teach_mode = (val == "1" || val == "true");
        } else if (key == "PanelTopmost") {
            s.panel_topmost = (val == "1" || val == "true");
        } else if (key == "PanelCompact") {
            s.panel_compact = (val == "1" || val == "true");
        } else if (key == "Panel") {
            sscanf(val.c_str(), "%d,%d,%d,%d", &s.panel_x, &s.panel_y, &s.panel_w, &s.panel_h);
        } else if (key == "Editor") {
            sscanf(val.c_str(), "%d,%d,%d,%d", &s.editor_x, &s.editor_y, &s.editor_w, &s.editor_h);
        } else if (key == "HideControls") {
            s.hide_controls = (val == "1" || val == "true");
        } else if (key == "ApplyMode") {
            s.apply_mode = atoi(val.c_str()) == 1 ? 1 : 0;
        } else if (key == "Transition") {
            s.transition = atoi(val.c_str()) == 1 ? 1 : 0;
        } else if (key == "TransitionKind") {
            s.transition_kind = std::clamp(atoi(val.c_str()), 0, 5);
            has_transition_kind = true;
        } else if (key == "TransitionMs") {
            s.transition_ms = std::clamp(atoi(val.c_str()), 100, 2000);
        } else if (key == "CaptureCursor") {
            s.capture_cursor = (val == "1" || val == "true");
        } else if (key == "CaptureFps") {
            s.capture_fps = atoi(val.c_str()) >= 60 ? 60 : 30;
        } else if (key == "LastSource") {
            s.last_source = val;
        } else if (key == "Quick") {
            s.quick = val;
        } else if (key == "Hotkeys") {
            s.hotkeys = (val == "1" || val == "true");
        } else if (key == "HotkeyMap") {
            s.hotkey_map = val;
        } else if (key == "LaserColor") {
            int v = atoi(val.c_str());
            s.laser_color = v < 0 || v > 3 ? 0 : v;
        } else if (key == "LaserSize") {
            int v = atoi(val.c_str());
            s.laser_size = v < 0 || v > 2 ? 1 : v;
        } else if (key == "CheckUpdates") {
            s.check_updates = (val == "1" || val == "true");
        } else if (key == "UpdateChannel") {
            s.update_channel = std::clamp(atoi(val.c_str()), 0, 1);
        } else if (key == "UpdatePolicy") {
            s.update_policy = std::clamp(atoi(val.c_str()), 0, 3);
        } else if (key == "TitleBar") {
            s.title_bar = (val == "1" || val == "true");
        } else if (key == "UpdateSeen") {
            s.update_seen = val;
        } else if (key == "RecordingsFolder") {
            s.rec_dir = val;
        } else if (key == "RecordAsk") {
            s.rec_ask = (val == "1" || val == "true");
        } else if (key == "RecordTopic") {
            s.rec_topic = val;
        } else if (key == "RecordFormat") {
            s.rec_format = std::clamp(atoi(val.c_str()), 0, 1);
        } else if (key == "RecordCodec") {
            s.rec_codec = std::clamp(atoi(val.c_str()), 0, 1);
        } else if (key == "RecordAudioCodec") {
            s.rec_audio_codec = std::clamp(atoi(val.c_str()), 0, 1);
        } else if (key == "RecordQuality") {
            s.rec_quality = std::clamp(atoi(val.c_str()), 0, 4);
        } else if (key == "RecordBitrateKbps") {
            int v = atoi(val.c_str());
            s.rec_bitrate_kbps = v >= 0 && v <= 100000 ? v : 0;
        } else if (key == "RecordFps") {
            s.rec_fps = atoi(val.c_str()) <= 30 ? 30 : 60;
        } else if (key == "RecordEncoder" && !val.empty()) {
            s.rec_encoder = val;
        } else if (key == "StreamUrl") {
            s.stream_url = val;
        } else if (key == "StreamKey") {
            s.stream_key = val;
        } else if (key == "StreamBitrateKbps") {
            s.stream_bitrate_kbps = std::clamp(atoi(val.c_str()), 500, 35000);
        } else if (key == "StreamAudioKbps") {
            s.stream_audio_kbps = std::clamp(atoi(val.c_str()), 64, 320);
        } else if (key == "StreamKeyintSec") {
            s.stream_keyint_sec = std::clamp(atoi(val.c_str()), 1, 10);
        } else if (key == "CountdownLabel") {
            s.countdown_label = val;
        } else if (key == "CountdownSeconds") {
            int v = atoi(val.c_str());
            s.countdown_secs = v < 5 || v > 24 * 3600 ? 180 : v;
        } else if (key == "CountdownPosition") {
            int v = atoi(val.c_str());
            s.countdown_pos = v < 0 || v > 4 ? 0 : v;
        } else if (key == "CountdownSound") {
            s.countdown_sound = (val == "1" || val == "true");
        } else if (key == "ZoomPercent") {
            int v = atoi(val.c_str());
            s.zoom_pct = v < 150 || v > 400 ? 200 : v;
        } else if (key == "ZoomSize") {
            int v = atoi(val.c_str());
            s.zoom_size = v < 0 || v > 2 ? 1 : v;
        } else if (key == "SpotlightDim") {
            int v = atoi(val.c_str());
            s.spot_dim = v < 20 || v > 95 ? 70 : v;
        }
    }

    // Safe migration from v1 settings.ini: preserve explicit dark mode and cut transition preference.
    if (loaded_schema < 2) {
        if (!has_theme_mode && s.dark_mode) {
            s.theme_mode = 1;
        }
        if (!has_transition_kind) {
            s.transition_kind = s.transition == 1 ? 0 : 1;
        }
        // Keep a pre-migration backup when upgrading a real user file.
        if (override_path.empty() && GetFileAttributesW(utf8_to_wide(path).c_str()) != INVALID_FILE_ATTRIBUTES) {
            std::wstring src = utf8_to_wide(path);
            std::wstring bak = src + L".v1.bak";
            if (GetFileAttributesW(bak.c_str()) == INVALID_FILE_ATTRIBUTES) {
                CopyFileW(src.c_str(), bak.c_str(), TRUE);
            }
        }
    }
    s.schema_version = Settings::kCurrentSchemaVersion;
    return s;
}

bool save_settings(const Settings &s, const std::string &override_path) {
    std::string path = override_path.empty() ? settings_path() : override_path;
    std::wstring wpath = utf8_to_wide(path);
    std::wstring wtmp = wpath + L".tmp";
    std::wstring wbak = wpath + L".bak";

    {
        std::ofstream out(wtmp, std::ios::trunc);
        if (!out) {
            return false;
        }
        out << "[AirScreen]\n";
        out << "SchemaVersion=" << Settings::kCurrentSchemaVersion << "\n";
        out << "Name=" << s.name << "\n";
        out << "AlwaysOnTop=" << (s.always_on_top ? 1 : 0) << "\n";
        out << "RequirePin=" << (s.require_pin ? 1 : 0) << "\n";
        out << "FillScreen=" << (s.fill_screen ? 1 : 0) << "\n";
        out << "DarkMode=" << (s.effective_dark_mode() ? 1 : 0) << "\n";
        out << "ThemeMode=" << s.theme_mode << "\n";
        out << "Width=" << s.width << "\n";
        out << "Height=" << s.height << "\n";
        out << "MaxFps=" << s.max_fps << "\n";
        out << "HighQuality=" << (s.high_quality ? 1 : 0) << "\n";
        out << "Smooth=" << (s.smooth ? 1 : 0) << "\n";
        out << "MicEnabled=" << (s.mic_enabled ? 1 : 0) << "\n";
        out << "MicDevice=" << s.mic_device << "\n";
        out << "MicGain=" << s.mic_gain_pct << "\n";
        out << "DesktopAudio=" << (s.desktop_audio ? 1 : 0) << "\n";
        out << "AudioOutDevice=" << s.audio_out_device << "\n";
        out << "QualityProfile=" << s.quality_profile << "\n";
        out << "NetworkMode=" << s.network_mode << "\n";
        out << "PowerMode=" << s.power_mode << "\n";
        out << "ConnectionPolicy=" << s.connection_policy << "\n";
        out << "StrictTrust=" << (s.strict_trust ? 1 : 0) << "\n";
        out << "AdvancedWorkspace=" << (s.advanced_workspace ? 1 : 0) << "\n";
        out << "CanvasHeight=" << s.canvas_h << "\n";
        out << "Framed=" << (s.framed ? 1 : 0) << "\n";
        out << "ScreenCaption=" << (s.screen_caption ? 1 : 0) << "\n";
        out << "ScreenText0=" << s.screen_text[0] << "\n";
        out << "ScreenText1=" << s.screen_text[1] << "\n";
        out << "Background=" << s.background << "\n";
        out << "BackgroundImage=" << s.background_image << "\n";
        for (int i = 0; i < 6; ++i) {
            out << "SceneText" << i << "=" << s.scene_text[i] << "\n";
        }
        out << "Window=" << s.win_x << "," << s.win_y << "," << s.win_w << "," << s.win_h << "\n";
        out << "Profile=" << s.profile << "\n";
        out << "PanelAuto=" << s.panel_auto << "\n";
        out << "TeachMode=" << (s.teach_mode ? 1 : 0) << "\n";
        out << "PanelTopmost=" << (s.panel_topmost ? 1 : 0) << "\n";
        out << "PanelCompact=" << (s.panel_compact ? 1 : 0) << "\n";
        out << "Panel=" << s.panel_x << "," << s.panel_y << "," << s.panel_w << "," << s.panel_h << "\n";
        out << "Editor=" << s.editor_x << "," << s.editor_y << "," << s.editor_w << "," << s.editor_h << "\n";
        out << "HideControls=" << (s.hide_controls ? 1 : 0) << "\n";
        out << "ApplyMode=" << s.apply_mode << "\n";
        out << "Transition=" << (s.transition_kind == 0 ? 1 : 0) << "\n";
        out << "TransitionKind=" << s.transition_kind << "\n";
        out << "TransitionMs=" << s.transition_ms << "\n";
        out << "CaptureCursor=" << (s.capture_cursor ? 1 : 0) << "\n";
        out << "CaptureFps=" << s.capture_fps << "\n";
        out << "LastSource=" << s.last_source << "\n";
        out << "Quick=" << s.quick << "\n";
        out << "Hotkeys=" << (s.hotkeys ? 1 : 0) << "\n";
        out << "HotkeyMap=" << s.hotkey_map << "\n";
        out << "LaserColor=" << s.laser_color << "\n";
        out << "LaserSize=" << s.laser_size << "\n";
        out << "CheckUpdates=" << (s.check_updates ? 1 : 0) << "\n";
        out << "UpdateChannel=" << s.update_channel << "\n";
        out << "UpdatePolicy=" << s.update_policy << "\n";
        out << "TitleBar=" << (s.title_bar ? 1 : 0) << "\n";
        out << "UpdateSeen=" << s.update_seen << "\n";
        out << "RecordingsFolder=" << s.rec_dir << "\n";
        out << "RecordAsk=" << (s.rec_ask ? 1 : 0) << "\n";
        out << "RecordTopic=" << s.rec_topic << "\n";
        out << "RecordFormat=" << s.rec_format << "\n";
        out << "RecordCodec=" << s.rec_codec << "\n";
        out << "RecordAudioCodec=" << s.rec_audio_codec << "\n";
        out << "RecordQuality=" << s.rec_quality << "\n";
        out << "RecordBitrateKbps=" << s.rec_bitrate_kbps << "\n";
        out << "RecordFps=" << s.rec_fps << "\n";
        out << "RecordEncoder=" << s.rec_encoder << "\n";
        out << "StreamUrl=" << s.stream_url << "\n";
        out << "StreamKey=" << s.stream_key << "\n";
        out << "StreamBitrateKbps=" << s.stream_bitrate_kbps << "\n";
        out << "StreamAudioKbps=" << s.stream_audio_kbps << "\n";
        out << "StreamKeyintSec=" << s.stream_keyint_sec << "\n";
        out << "CountdownLabel=" << s.countdown_label << "\n";
        out << "CountdownSeconds=" << s.countdown_secs << "\n";
        out << "CountdownPosition=" << s.countdown_pos << "\n";
        out << "CountdownSound=" << (s.countdown_sound ? 1 : 0) << "\n";
        out << "ZoomPercent=" << s.zoom_pct << "\n";
        out << "ZoomSize=" << s.zoom_size << "\n";
        out << "SpotlightDim=" << s.spot_dim << "\n";
        out.flush();
        if (!out) {
            return false;
        }
    }

    if (GetFileAttributesW(wpath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        CopyFileW(wpath.c_str(), wbak.c_str(), FALSE);
    }
    return MoveFileExW(wtmp.c_str(), wpath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

std::string find_mac_address() {
    ULONG buflen = sizeof(IP_ADAPTER_ADDRESSES);
    auto *addresses = (IP_ADAPTER_ADDRESSES *) malloc(buflen);
    if (!addresses) {
        return {};
    }
    if (GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, addresses, &buflen) == ERROR_BUFFER_OVERFLOW) {
        free(addresses);
        addresses = (IP_ADAPTER_ADDRESSES *) malloc(buflen);
        if (!addresses) {
            return {};
        }
    }
    std::string mac;
    if (GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, addresses, &buflen) == NO_ERROR) {
        for (auto *a = addresses; a; a = a->Next) {
            if (a->PhysicalAddressLength != 6 || a->OperStatus != IfOperStatusUp) {
                continue;
            }
            if (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211) {
                continue;
            }
            char buf[32];
            snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x",
                     a->PhysicalAddress[0], a->PhysicalAddress[1], a->PhysicalAddress[2],
                     a->PhysicalAddress[3], a->PhysicalAddress[4], a->PhysicalAddress[5]);
            mac = buf;
            break;
        }
    }
    free(addresses);
    return mac;
}

std::string random_mac_address() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<int> dist(0, 255);
    unsigned b0 = ((unsigned) dist(gen) & 0xFEu) | 0x02u; // locally administered unicast
    char buf[32];
    snprintf(buf, sizeof(buf), "%02x:%02x:%02x:%02x:%02x:%02x",
             b0, dist(gen), dist(gen), dist(gen), dist(gen), dist(gen));
    return buf;
}

bool ensure_firewall_rule() {
    wchar_t exe[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) {
        return false;
    }
    // Reject quotes or shell metacharacters in executable path (hardening against argument injection).
    if (wcschr(exe, L'"') || wcschr(exe, L'&') || wcschr(exe, L'|') || wcschr(exe, L';')) {
        return false;
    }
    auto run_netsh = [](const std::wstring &params) {
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"runas";
        sei.lpFile = L"netsh.exe";
        sei.lpParameters = params.c_str();
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei)) {
            return false;
        }
        if (sei.hProcess) {
            WaitForSingleObject(sei.hProcess, 15000);
            CloseHandle(sei.hProcess);
        }
        return true;
    };
    // Invoke netsh.exe directly (no cmd.exe intermediary).
    run_netsh(L"advfirewall firewall delete rule name=\"AirScreen\"");
    std::wstring add = L"advfirewall firewall add rule name=\"AirScreen\" dir=in action=allow program=\"";
    add += exe;
    add += L"\" enable=yes profile=private,domain";
    return run_netsh(add);
}

bool is_safe_file_path(const std::wstring &path) {
    if (path.empty() || path.size() > 32000) {
        return false;
    }
    // Disallow control characters and null bytes
    for (wchar_t c : path) {
        if (c < 32) {
            return false;
        }
    }
    // Disallow path traversal segments (".." between path separators)
    size_t pos = 0;
    while (pos < path.size()) {
        size_t next = path.find_first_of(L"\\/", pos);
        std::wstring seg = (next == std::wstring::npos) ? path.substr(pos) : path.substr(pos, next - pos);
        if (seg == L"..") {
            return false;
        }
        if (!seg.empty()) {
            size_t dot = seg.find(L'.');
            std::wstring stem = (dot == std::wstring::npos) ? seg : seg.substr(0, dot);
            std::transform(stem.begin(), stem.end(), stem.begin(), ::towupper);
            if (is_reserved_win_name(stem)) {
                return false;
            }
        }
        if (next == std::wstring::npos) {
            break;
        }
        pos = next + 1;
    }
    return true;
}

bool is_safe_media_extension(const std::wstring &path) {
    if (!is_safe_file_path(path)) {
        return false;
    }
    size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) {
        return false;
    }
    std::wstring ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
    static const wchar_t *kAllowed[] = {
        L".png", L".jpg", L".jpeg", L".bmp", L".gif", L".tif", L".tiff", L".webp",
        L".mp3", L".wav", L".wma",  L".m4a", L".aac", L".flac", L".mp4", L".mkv",
    };
    for (const wchar_t *ok : kAllowed) {
        if (ext == ok) {
            return true;
        }
    }
    return false;
}

} // namespace airscreen
