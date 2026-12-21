#pragma once

#include <windows.h>
#include <string>

namespace airscreen {

// Where releases are published; the update check asks GitHub for the newest one here.
constexpr const wchar_t *kReleasesUrl = L"https://github.com/KUnKUN55/airscreen/releases";

enum class UpdateChannel {
    Stable = 0,
    Preview = 1,
};

enum class UpdatePolicy {
    AutoDownload = 0,
    NotifyBeforeDownload = 1,
    NotifyOnly = 2,
    Manual = 3,
};

struct UpdateInfo {
    std::string version;
    std::string release_url;
    std::string release_notes;
    bool prerelease = false;
};

struct SignatureCheckResult {
    bool signed_valid = false;
    std::string summary;
};

// "2.0.0" (or "v2.0.0") newer than "1.4.1"? Missing parts count as 0; rejects downgrades.
bool version_newer(const std::string &candidate, const std::string &current);

// Validates that a candidate version string contains only safe semver digits and dots (prevents URL/path injection).
bool is_valid_version_string(const std::string &v);

// Validates that an update URL strictly points to this project's official GitHub releases.
bool is_trusted_release_url(const std::string &url);

// Parses a "<64-hex>  <filename>" entry from SHA256SUMS.txt safely; returns lowercase 64-char hex or empty string.
std::string parse_sha256_entry(const std::string &sums_text, const std::string &filename);

// Verifies Windows Authenticode digital signature via WinVerifyTrust (reports valid publisher or unsigned state).
SignatureCheckResult verify_authenticode_signature(const std::wstring &file_path);

// Asks GitHub for the latest release on a background thread. If newer than `current`, posts `msg` to `hwnd`
// with lParam a heap std::wstring* (receiver deletes) holding "<version>\n<release page url>\n<release notes>".
void check_for_update_async(HWND hwnd, UINT msg, const std::string &current,
                            UpdateChannel channel = UpdateChannel::Stable);

constexpr WPARAM kUpdateReady = 1000;
constexpr WPARAM kUpdateFailed = 1001;
void download_update_async(HWND hwnd, UINT msg, const std::string &version);

// Runs a verified installer silently; it closes AirScreen, installs, and starts the new version.
bool run_installer(const std::wstring &path);

} // namespace airscreen
