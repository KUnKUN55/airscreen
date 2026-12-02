#pragma once

#include "scene.h"
#include "settings.h"

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace airscreen {

// ---- Recording: where clips go, what they're called, and whether the disk can hold them ----

// The folder clips are saved in: the one chosen in the recording dialog, or Videos\AirScreen. Created if missing.
std::wstring recordings_folder(const Settings &s);
// Free bytes on the drive holding `dir` (0 when unknown).
uint64_t free_bytes(const std::wstring &dir);
// "12.4 GB", "850 MB".
std::wstring format_bytes(uint64_t bytes);
// "about 1 hour 40 minutes" of recording left in `bytes` at `per_hour`.
std::wstring format_duration(uint64_t bytes, uint64_t per_hour);
// A file name with the characters Windows refuses replaced, trimmed, never empty.
std::wstring safe_file_name(const std::wstring &name);
// "<dir>\<name>.mp4", or "<name> (2).mp4" and so on if that clip already exists.
std::wstring unique_clip_path(const std::wstring &dir, const std::wstring &name);
// "Mathematics - Fractions - 2026-12-02 14.05", the topic left out when empty.
std::wstring clip_name(const std::wstring &subject, const std::wstring &topic);

// Asks for the folder clips are saved in and keeps it in `s`. False when cancelled.
bool choose_recordings_folder(HWND owner, Settings &s);
// Before a recording: the name and folder, with the free space and how long it lasts. Remembers the folder and
// topic in `s`. False when cancelled. `path` is the clip's full path.
bool ask_recording(HWND owner, Settings &s, const std::wstring &subject, int canvas_h, std::wstring &path);

// ---- Countdown timer and the waiting room ----

// What the countdown shows: started from the dialog, or by the waiting room.
bool ask_countdown(HWND owner, Settings &s);
// The waiting room's text, time, scene and music for this profile. False when cancelled.
bool ask_waiting_room(HWND owner, Profile &p);

// "4:59", "1:02:03".
std::wstring clock_text(int seconds);
// The layer added on top of whatever is on air while a countdown runs. `big` is the waiting room's own large one.
// `urgent` turns it amber for the last ten seconds.
Layer countdown_layer(const std::wstring &text, int pos, bool big, bool boxed, bool urgent);
// The built-in waiting room picture, when the profile hasn't chosen one of its own scenes.
Scene waiting_scene();
// Layer ids AirScreen adds on air by itself, never used by a profile (whose ids count up from 1).
constexpr uint32_t kCountdownLayerId = 0xFFFFFF01u;

// A soft three-note chime for "time's up", played through the default output (students hear it when the
// computer's sound is shared).
void play_chime();

// Background music before class: a sound file played on a loop through Windows' media player (MCI), or a web
// link opened in the browser (which AirScreen can't stop; the teacher closes it there).
class BackgroundMusic {
public:
    ~BackgroundMusic() { stop(); }
    // False with a reason when the file can't be played.
    bool play(HWND notify, const std::wstring &source, int volume, std::wstring *err);
    void set_volume(int volume);
    // Fades out over about a second and a half, then stops.
    void fade_out();
    void stop();
    bool playing() const { return open_; }
    // MM_MCINOTIFY reached the window: playback finished, so it loops.
    void on_notify(WPARAM flags);
    // Steps the fade; call every ~100 ms while fading(). True when finished.
    bool fade_step();
    bool fading() const { return fade_ > 0; }

private:
    bool open_ = false;
    bool looping_by_notify_ = false;
    HWND notify_ = nullptr;
    int volume_ = 40;
    int fade_ = 0; // steps left
};

} // namespace airscreen
