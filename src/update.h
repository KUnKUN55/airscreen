#pragma once

#include <windows.h>
#include <string>

namespace airscreen {

// Where releases are published; the update check asks GitHub for the newest one here.
constexpr const wchar_t *kReleasesUrl = L"https://github.com/KUnKUN55/airscreen/releases";

// "1.3.0" (or "v1.3.0") newer than "1.2.2"? Missing parts count as 0; anything after the numbers is ignored.
bool version_newer(const std::string &candidate, const std::string &current);

// Asks GitHub for the latest release on a background thread. If it is newer than `current`, posts `msg` to
// `hwnd` with lParam a heap std::wstring* (the receiver deletes it) holding "<version>\n<release page url>".
// Nothing is sent but a plain HTTPS request with a generic user agent; failures are only logged.
void check_for_update_async(HWND hwnd, UINT msg, const std::string &current);

// Every newer release is required: AirScreen downloads its installer from this project's GitHub release, checks
// it against the release's SHA256SUMS.txt, and runs it. Progress is posted to `hwnd` as `msg` with wParam the
// percent done (0..100); at the end wParam is kUpdateReady with lParam a heap std::wstring* of the verified
// installer's path, or kUpdateFailed with lParam a heap std::wstring* saying what went wrong. The receiver
// deletes the string.
constexpr WPARAM kUpdateReady = 1000;
constexpr WPARAM kUpdateFailed = 1001;
void download_update_async(HWND hwnd, UINT msg, const std::string &version);
// Runs a verified installer silently; it closes AirScreen, installs, and starts the new version.
bool run_installer(const std::wstring &path);

} // namespace airscreen
