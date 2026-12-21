/* Classroom tools: the recording dialog (name, folder, free space), the countdown timer, the waiting room before
 * class with its music, and the chime when time is up. */

#include "classroom.h"
#include "recorder.h"
#include "app/resource.h"

#include <windowsx.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "comctl32.lib")

namespace airscreen {
namespace {

HINSTANCE module() {
    return GetModuleHandleW(nullptr);
}

std::wstring utf16(const std::string &s) {
    if (s.empty()) {
        return {};
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}

std::string utf8(const std::wstring &w) {
    if (w.empty()) {
        return {};
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t) n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring dlg_text(HWND h, int id) {
    HWND c = GetDlgItem(h, id);
    int n = GetWindowTextLengthW(c);
    std::wstring s((size_t) n, 0);
    if (n > 0) {
        GetWindowTextW(c, s.data(), n + 1);
    }
    return s;
}

std::wstring trim(const std::wstring &s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) {
        return {};
    }
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

// A folder picked with the modern dialog. False when cancelled.
bool pick_folder(HWND owner, std::wstring &dir) {
    IFileOpenDialog *dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        return false;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Save recordings in");
    IShellItem *start = nullptr;
    if (!dir.empty() && SUCCEEDED(SHCreateItemFromParsingName(dir.c_str(), nullptr, IID_PPV_ARGS(&start)))) {
        dlg->SetFolder(start);
        start->Release();
    }
    bool ok = false;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                dir = path;
                CoTaskMemFree(path);
                ok = true;
            }
            item->Release();
        }
    }
    dlg->Release();
    return ok;
}

// ---- Recording dialog ----

struct RecordDlg {
    Settings *s;
    std::wstring subject;
    int canvas_h;
    std::wstring dir;
    std::wstring *path;
    bool name_typed = false; // the teacher wrote their own file name: stop suggesting one
    bool filling = false;
};

void record_refresh(HWND h, RecordDlg *st) {
    std::wstring name = safe_file_name(dlg_text(h, IDC_REC_NAME));
    std::wstring path = unique_clip_path(st->dir, name);
    SetDlgItemTextW(h, IDC_REC_PATH, (L"Will be saved as:  " + path).c_str());
    uint64_t free = free_bytes(st->dir);
    uint64_t per_hour = Recorder::bytes_per_hour(st->canvas_h);
    std::wstring space;
    if (free == 0) {
        space = L"Couldn't read the free space on this drive.";
    } else {
        space = L"Free space: " + format_bytes(free) + L", enough for " + format_duration(free, per_hour) +
                L" of recording at this canvas size.";
        if (free < per_hour) {
            space += L"\r\n⚠ Less than one hour. Free some space or choose another drive before a long class.";
        }
    }
    SetDlgItemTextW(h, IDC_REC_SPACE, space.c_str());
}

void record_suggest(HWND h, RecordDlg *st) {
    if (st->name_typed) {
        return;
    }
    st->filling = true;
    SetDlgItemTextW(h, IDC_REC_NAME,
                    clip_name(trim(dlg_text(h, IDC_REC_SUBJECT)), trim(dlg_text(h, IDC_REC_TOPIC))).c_str());
    st->filling = false;
}

INT_PTR CALLBACK record_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto *st = (RecordDlg *) GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_INITDIALOG: {
        st = (RecordDlg *) l;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) st);
        st->filling = true;
        SetDlgItemTextW(h, IDC_REC_SUBJECT, st->subject.c_str());
        SetDlgItemTextW(h, IDC_REC_TOPIC, utf16(st->s->rec_topic).c_str());
        SetDlgItemTextW(h, IDC_REC_DIR, st->dir.c_str());
        CheckDlgButton(h, IDC_REC_ASK, st->s->rec_ask ? BST_CHECKED : BST_UNCHECKED);
        st->filling = false;
        record_suggest(h, st);
        record_refresh(h, st);
        SetFocus(GetDlgItem(h, IDC_REC_TOPIC));
        SendDlgItemMessageW(h, IDC_REC_TOPIC, EM_SETSEL, 0, -1);
        return FALSE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_REC_SUBJECT:
        case IDC_REC_TOPIC:
            if (HIWORD(w) == EN_CHANGE && !st->filling) {
                record_suggest(h, st);
                record_refresh(h, st);
            }
            return TRUE;
        case IDC_REC_NAME:
            if (HIWORD(w) == EN_CHANGE && !st->filling) {
                st->name_typed = !trim(dlg_text(h, IDC_REC_NAME)).empty();
                record_refresh(h, st);
            }
            return TRUE;
        case IDC_REC_BROWSE: {
            std::wstring dir = st->dir;
            if (pick_folder(h, dir)) {
                st->dir = dir;
                SetDlgItemTextW(h, IDC_REC_DIR, dir.c_str());
                record_refresh(h, st);
            }
            return TRUE;
        }
        case IDOK: {
            CreateDirectoryW(st->dir.c_str(), nullptr);
            if (GetFileAttributesW(st->dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
                MessageBoxW(h, L"That folder can't be used. Choose another one.", L"AirScreen", MB_OK | MB_ICONWARNING);
                return TRUE;
            }
            uint64_t free = free_bytes(st->dir);
            uint64_t need = Recorder::bytes_per_hour(st->canvas_h);
            if (free && free < need / 6) { // under ten minutes
                std::wstring q = L"Only " + format_bytes(free) + L" is free on this drive, enough for about " +
                                 format_duration(free, need) + L".\n\nRecord anyway?";
                if (MessageBoxW(h, q.c_str(), L"AirScreen", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
                    return TRUE;
                }
            }
            *st->path = unique_clip_path(st->dir, safe_file_name(dlg_text(h, IDC_REC_NAME)));
            st->s->rec_dir = utf8(st->dir);
            st->s->rec_topic = utf8(trim(dlg_text(h, IDC_REC_TOPIC)));
            st->s->rec_ask = IsDlgButtonChecked(h, IDC_REC_ASK) == BST_CHECKED;
            EndDialog(h, IDOK);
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

// ---- Countdown dialog ----

const wchar_t *kPositions[] = {L"Top right", L"Top left", L"Bottom right", L"Bottom left", L"Bottom centre"};

INT_PTR CALLBACK countdown_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto *s = (Settings *) GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_INITDIALOG: {
        s = (Settings *) l;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) s);
        SetDlgItemTextW(h, IDC_CD_LABEL, utf16(s->countdown_label).c_str());
        SetDlgItemInt(h, IDC_CD_MIN, (UINT) (s->countdown_secs / 60), FALSE);
        SetDlgItemInt(h, IDC_CD_SEC, (UINT) (s->countdown_secs % 60), FALSE);
        for (auto *p : kPositions) {
            SendDlgItemMessageW(h, IDC_CD_POS, CB_ADDSTRING, 0, (LPARAM) p);
        }
        SendDlgItemMessageW(h, IDC_CD_POS, CB_SETCURSEL, (WPARAM) s->countdown_pos, 0);
        CheckDlgButton(h, IDC_CD_SOUND, s->countdown_sound ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(w);
        if (id >= IDC_CD_P1 && id <= IDC_CD_P10) {
            const int mins[] = {1, 3, 5, 10};
            SetDlgItemInt(h, IDC_CD_MIN, (UINT) mins[id - IDC_CD_P1], FALSE);
            SetDlgItemInt(h, IDC_CD_SEC, 0, FALSE);
            return TRUE;
        }
        if (id == IDOK) {
            int total = (int) GetDlgItemInt(h, IDC_CD_MIN, nullptr, FALSE) * 60 +
                        (int) GetDlgItemInt(h, IDC_CD_SEC, nullptr, FALSE);
            if (total < 5 || total > 24 * 3600) {
                MessageBoxW(h, L"Choose a time between 5 seconds and 24 hours.", L"AirScreen", MB_OK | MB_ICONINFORMATION);
                return TRUE;
            }
            s->countdown_secs = total;
            s->countdown_label = utf8(trim(dlg_text(h, IDC_CD_LABEL)));
            int pos = (int) SendDlgItemMessageW(h, IDC_CD_POS, CB_GETCURSEL, 0, 0);
            s->countdown_pos = pos < 0 ? 0 : pos;
            s->countdown_sound = IsDlgButtonChecked(h, IDC_CD_SOUND) == BST_CHECKED;
            EndDialog(h, IDOK);
            return TRUE;
        }
        if (id == IDCANCEL) {
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    }
    return FALSE;
}

// ---- Waiting room dialog ----

INT_PTR CALLBACK waitroom_proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto *p = (Profile *) GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
    case WM_INITDIALOG: {
        p = (Profile *) l;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR) p);
        const WaitRoom &wr = p->wait;
        SetDlgItemTextW(h, IDC_WR_TITLE, wr.title.c_str());
        SetDlgItemInt(h, IDC_WR_MIN, (UINT) wr.minutes, FALSE);
        SendDlgItemMessageW(h, IDC_WR_SCENE, CB_ADDSTRING, 0, (LPARAM) L"Built-in title card");
        SendDlgItemMessageW(h, IDC_WR_NEXT, CB_ADDSTRING, 0, (LPARAM) L"The scene on air when it starts");
        int scene_sel = 0, next_sel = 0;
        for (size_t i = 0; i < p->scenes.size(); ++i) {
            SendDlgItemMessageW(h, IDC_WR_SCENE, CB_ADDSTRING, 0, (LPARAM) p->scenes[i].name.c_str());
            SendDlgItemMessageW(h, IDC_WR_NEXT, CB_ADDSTRING, 0, (LPARAM) p->scenes[i].name.c_str());
            if (p->scenes[i].id == wr.scene) {
                scene_sel = (int) i + 1;
            }
            if (p->scenes[i].id == wr.next) {
                next_sel = (int) i + 1;
            }
        }
        SendDlgItemMessageW(h, IDC_WR_SCENE, CB_SETCURSEL, (WPARAM) scene_sel, 0);
        SendDlgItemMessageW(h, IDC_WR_NEXT, CB_SETCURSEL, (WPARAM) next_sel, 0);
        CheckDlgButton(h, IDC_WR_PLAY, wr.music_on ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(h, IDC_WR_MUSIC, wr.music.c_str());
        SendDlgItemMessageW(h, IDC_WR_VOL, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        SendDlgItemMessageW(h, IDC_WR_VOL, TBM_SETPOS, TRUE, wr.volume);
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_WR_BROWSE: {
            wchar_t file[MAX_PATH] = {};
            OPENFILENAMEW ofn = {sizeof(ofn)};
            ofn.hwndOwner = h;
            ofn.lpstrFilter = L"Music (*.mp3;*.wav;*.wma;*.m4a;*.aac)\0*.mp3;*.wav;*.wma;*.m4a;*.aac\0All files\0*.*\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = MAX_PATH;
            ofn.lpstrTitle = L"Background music";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&ofn)) {
                SetDlgItemTextW(h, IDC_WR_MUSIC, file);
                CheckDlgButton(h, IDC_WR_PLAY, BST_CHECKED);
            }
            return TRUE;
        }
        case IDOK: {
            int minutes = (int) GetDlgItemInt(h, IDC_WR_MIN, nullptr, FALSE);
            if (minutes < 1 || minutes > 240) {
                MessageBoxW(h, L"Choose between 1 and 240 minutes.", L"AirScreen", MB_OK | MB_ICONINFORMATION);
                return TRUE;
            }
            WaitRoom &wr = p->wait;
            wr.title = trim(dlg_text(h, IDC_WR_TITLE));
            wr.minutes = minutes;
            int si = (int) SendDlgItemMessageW(h, IDC_WR_SCENE, CB_GETCURSEL, 0, 0);
            int ni = (int) SendDlgItemMessageW(h, IDC_WR_NEXT, CB_GETCURSEL, 0, 0);
            wr.scene = si > 0 && si <= (int) p->scenes.size() ? p->scenes[(size_t) si - 1].id : 0;
            wr.next = ni > 0 && ni <= (int) p->scenes.size() ? p->scenes[(size_t) ni - 1].id : 0;
            wr.music = trim(dlg_text(h, IDC_WR_MUSIC));
            wr.music_on = IsDlgButtonChecked(h, IDC_WR_PLAY) == BST_CHECKED && !wr.music.empty();
            wr.volume = (int) SendDlgItemMessageW(h, IDC_WR_VOL, TBM_GETPOS, 0, 0);
            EndDialog(h, IDOK);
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

} // namespace

std::wstring recordings_folder(const Settings &s) {
    std::wstring dir = utf16(s.rec_dir);
    if (!dir.empty()) {
        CreateDirectoryW(dir.c_str(), nullptr);
        if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return dir;
        }
    }
    PWSTR videos = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, KF_FLAG_CREATE, nullptr, &videos))) {
        dir = videos;
    } else {
        dir = app_data_dir();
    }
    CoTaskMemFree(videos);
    dir += L"\\AirScreen";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

uint64_t free_bytes(const std::wstring &dir) {
    ULARGE_INTEGER avail = {};
    if (dir.empty() || !GetDiskFreeSpaceExW(dir.c_str(), &avail, nullptr, nullptr)) {
        return 0;
    }
    return avail.QuadPart;
}

std::wstring format_bytes(uint64_t b) {
    wchar_t s[32];
    if (b >= 1000ull * 1000 * 1000) {
        swprintf_s(s, L"%.1f GB", (double) b / 1e9);
    } else {
        swprintf_s(s, L"%.0f MB", (double) b / 1e6);
    }
    return s;
}

std::wstring format_duration(uint64_t bytes, uint64_t per_hour) {
    if (!per_hour) {
        return L"?";
    }
    uint64_t minutes = bytes * 60 / per_hour;
    wchar_t s[64];
    if (minutes >= 120) {
        swprintf_s(s, L"about %llu hours", (unsigned long long) (minutes / 60));
    } else if (minutes >= 60) {
        swprintf_s(s, L"about 1 hour %llu minutes", (unsigned long long) (minutes - 60));
    } else {
        swprintf_s(s, L"about %llu minutes", (unsigned long long) minutes);
    }
    return s;
}

std::wstring safe_file_name(const std::wstring &name) {
    std::wstring out;
    for (wchar_t c : name) {
        out += (c < 32 || wcschr(L"<>:\"/\\|?*", c)) ? L'-' : c;
    }
    out = trim(out);
    while (!out.empty() && (out.back() == L'.' || out.back() == L' ')) {
        out.pop_back(); // Windows drops trailing dots and spaces
    }
    if (out.size() > 150) {
        out.resize(150);
    }
    if (out.size() > 4) {
        std::wstring ext = out.substr(out.size() - 4);
        for (auto &c : ext) {
            c = (wchar_t) towlower(c);
        }
        if (ext == L".mp4") {
            out.resize(out.size() - 4);
        }
    }
    return out.empty() ? std::wstring(L"AirScreen clip") : out;
}

std::wstring unique_clip_path(const std::wstring &dir, const std::wstring &name) {
    std::wstring path = dir + L"\\" + name + L".mp4";
    for (int i = 2; i < 1000; ++i) {
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW((path + L".part").c_str()) == INVALID_FILE_ATTRIBUTES) {
            break;
        }
        path = dir + L"\\" + name + L" (" + std::to_wstring(i) + L").mp4";
    }
    return path;
}

std::wstring clip_name(const std::wstring &subject, const std::wstring &topic) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t when[64];
    swprintf_s(when, L"%04d-%02d-%02d %02d.%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    std::wstring name;
    if (!subject.empty()) {
        name += subject + L" - ";
    }
    if (!topic.empty()) {
        name += topic + L" - ";
    }
    return name + when;
}

bool choose_recordings_folder(HWND owner, Settings &s) {
    std::wstring dir = recordings_folder(s);
    if (!pick_folder(owner, dir)) {
        return false;
    }
    s.rec_dir = utf8(dir);
    return true;
}

bool ask_recording(HWND owner, Settings &s, const std::wstring &subject, int canvas_h, std::wstring &path) {
    RecordDlg st{&s, subject, canvas_h, recordings_folder(s), &path};
    return DialogBoxParamW(module(), MAKEINTRESOURCEW(IDD_RECORD), owner, record_proc, (LPARAM) &st) == IDOK;
}

bool ask_countdown(HWND owner, Settings &s) {
    return DialogBoxParamW(module(), MAKEINTRESOURCEW(IDD_COUNTDOWN), owner, countdown_proc, (LPARAM) &s) == IDOK;
}

bool ask_waiting_room(HWND owner, Profile &p) {
    return DialogBoxParamW(module(), MAKEINTRESOURCEW(IDD_WAITROOM), owner, waitroom_proc, (LPARAM) &p) == IDOK;
}

std::wstring clock_text(int seconds) {
    seconds = (std::max)(0, seconds);
    wchar_t s[32];
    if (seconds >= 3600) {
        swprintf_s(s, L"%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
    } else {
        swprintf_s(s, L"%d:%02d", seconds / 60, seconds % 60);
    }
    return s;
}

Layer countdown_layer(const std::wstring &text, int pos, bool big, bool boxed, bool urgent) {
    Layer l;
    l.id = kCountdownLayerId;
    l.type = LayerType::Text;
    l.name = L"Countdown";
    l.text = text;
    l.bold = true;
    l.align = 1;
    l.locked = true;
    l.box = BoxStyle::Solid;
    l.box_on = boxed;
    l.box_opacity = 0.9f;
    l.radius = 0.018f;
    l.box_color = urgent ? 0xffd97706 : 0xff14213d;
    l.color = 0xffffffff;
    if (big) {
        // The waiting room: the title and the time, large in the middle.
        l.x = 0.12f, l.y = 0.30f, l.w = 0.76f, l.h = 0.40f;
        l.font = 0.13f;
        l.padding = 0.03f;
        return l;
    }
    l.font = 0.07f;
    l.padding = 0.014f;
    l.w = text.find(L'\n') == std::wstring::npos && text.size() <= 6 ? 0.16f : 0.30f;
    l.h = 0.12f;
    const float m = 0.025f;
    switch (pos) {
    case 1:
        l.x = m, l.y = m * 16 / 9;
        break;
    case 2:
        l.x = 1 - l.w - m, l.y = 1 - l.h - m * 16 / 9;
        break;
    case 3:
        l.x = m, l.y = 1 - l.h - m * 16 / 9;
        break;
    case 4:
        l.x = 0.5f - l.w / 2, l.y = 1 - l.h - m * 16 / 9;
        break;
    default:
        l.x = 1 - l.w - m, l.y = m * 16 / 9;
        break;
    }
    return l;
}

Scene waiting_scene() {
    Scene s;
    s.id = 0xFFFFFF02u;
    s.name = L"Waiting room";
    s.backdrop = Backdrop::Colors;
    s.mood = 1; // blue
    return s;
}

void play_chime() {
    // Synthesised once: three soft bell notes (E5, G#5, B5) with a gentle decay, 16-bit mono WAV in memory.
    static std::vector<unsigned char> wav;
    if (wav.empty()) {
        const int rate = 44100;
        const double notes[3] = {659.25, 830.61, 987.77};
        const double gap = 0.22, len = 1.6;
        int total = (int) ((gap * 2 + len) * rate);
        std::vector<int16_t> pcm((size_t) total, 0);
        for (int n = 0; n < 3; ++n) {
            int start = (int) (gap * n * rate);
            for (int i = 0; start + i < total && i < (int) (len * rate); ++i) {
                double t = (double) i / rate;
                double env = std::exp(-3.2 * t) * (std::min)(1.0, t * 200.0);
                double v = std::sin(2 * 3.14159265 * notes[n] * t) + 0.25 * std::sin(4 * 3.14159265 * notes[n] * t);
                int s = pcm[(size_t) (start + i)] + (int) (v * env * 7000.0);
                pcm[(size_t) (start + i)] = (int16_t) std::clamp(s, -32000, 32000);
            }
        }
        uint32_t data = (uint32_t) pcm.size() * 2;
        auto put32 = [&](uint32_t v) {
            for (int i = 0; i < 4; ++i) {
                wav.push_back((unsigned char) (v >> (8 * i)));
            }
        };
        auto put16 = [&](uint16_t v) {
            wav.push_back((unsigned char) v);
            wav.push_back((unsigned char) (v >> 8));
        };
        wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
        put32(36 + data);
        wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
        put32(16);
        put16(1);
        put16(1);
        put32(rate);
        put32(rate * 2);
        put16(2);
        put16(16);
        wav.insert(wav.end(), {'d', 'a', 't', 'a'});
        put32(data);
        const unsigned char *bytes = (const unsigned char *) pcm.data();
        wav.insert(wav.end(), bytes, bytes + data);
    }
    PlaySoundW((LPCWSTR) wav.data(), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

// ---- Background music ----

bool BackgroundMusic::play(HWND notify, const std::wstring &source, int volume, std::wstring *err) {
    stop();
    std::wstring src = trim(source);
    if (src.empty()) {
        return false;
    }
    if (src.rfind(L"https://", 0) == 0 || src.rfind(L"http://", 0) == 0) {
        // A link (a playlist, a radio stream): the browser plays it; AirScreen can't stop or fade it.
        ShellExecuteW(nullptr, L"open", src.c_str(), nullptr, nullptr, SW_SHOWNOACTIVATE);
        return true;
    }
    if (GetFileAttributesW(src.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (err) {
            *err = L"The music file wasn't found: " + src;
        }
        return false;
    }
    notify_ = notify;
    std::wstring open = L"open \"" + src + L"\" type mpegvideo alias airscreen_bgm";
    MCIERROR e = mciSendStringW(open.c_str(), nullptr, 0, nullptr);
    if (e) {
        wchar_t msg[256] = {};
        mciGetErrorStringW(e, msg, 256);
        if (err) {
            *err = L"The music couldn't be played: " + std::wstring(msg);
        }
        return false;
    }
    open_ = true;
    fade_ = 0;
    set_volume(volume);
    // "repeat" loops by itself where the player supports it; otherwise the end is reported and it starts over.
    looping_by_notify_ = mciSendStringW(L"play airscreen_bgm from 0 repeat", nullptr, 0, nullptr) != 0;
    if (looping_by_notify_) {
        mciSendStringW(L"play airscreen_bgm from 0 notify", nullptr, 0, notify_);
    }
    return true;
}

void BackgroundMusic::set_volume(int volume) {
    volume_ = std::clamp(volume, 0, 100);
    if (open_) {
        wchar_t cmd[64];
        swprintf_s(cmd, L"setaudio airscreen_bgm volume to %d", volume_ * 10);
        mciSendStringW(cmd, nullptr, 0, nullptr);
    }
}

void BackgroundMusic::fade_out() {
    if (open_ && !fade_) {
        fade_ = 15;
    }
}

bool BackgroundMusic::fade_step() {
    if (!open_ || fade_ <= 0) {
        return true;
    }
    --fade_;
    int v = volume_ * fade_ / 15;
    wchar_t cmd[64];
    swprintf_s(cmd, L"setaudio airscreen_bgm volume to %d", v * 10);
    mciSendStringW(cmd, nullptr, 0, nullptr);
    if (fade_ == 0) {
        stop();
        return true;
    }
    return false;
}

void BackgroundMusic::on_notify(WPARAM flags) {
    if (open_ && looping_by_notify_ && flags == MCI_NOTIFY_SUCCESSFUL) {
        mciSendStringW(L"play airscreen_bgm from 0 notify", nullptr, 0, notify_);
    }
}

void BackgroundMusic::stop() {
    if (open_) {
        mciSendStringW(L"stop airscreen_bgm", nullptr, 0, nullptr);
        mciSendStringW(L"close airscreen_bgm", nullptr, 0, nullptr);
    }
    open_ = false;
    fade_ = 0;
}

} // namespace airscreen
