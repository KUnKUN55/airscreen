/* Updates: verified HTTPS GitHub Releases integration supporting Stable & Preview channels,
 * user-controlled policies (Auto, Notify, Manual), strict SHA-256 verification, downgrade protection,
 * user-isolated download directory (%LOCALAPPDATA%\AirScreen\Updates), and Windows Authenticode inspection. */

#include "update.h"
#include "diagnostics.h"
#include "settings.h"

#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wintrust.h>
#include <softpub.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "wintrust.lib")

namespace airscreen {
namespace {

std::vector<int> parse_version(const std::string &v) {
    std::vector<int> out;
    size_t i = 0;
    while (i < v.size() && !isdigit((unsigned char) v[i])) {
        ++i; // "v2.0.0"
    }
    while (i < v.size() && isdigit((unsigned char) v[i])) {
        int n = 0;
        while (i < v.size() && isdigit((unsigned char) v[i])) {
            n = n * 10 + (v[i] - '0');
            if (n > 100000) {
                n = 100000;
            }
            ++i;
        }
        out.push_back(n);
        if (i < v.size() && v[i] == '.') {
            ++i;
        } else {
            break;
        }
    }
    return out;
}

std::string json_string(const std::string &body, const char *key, size_t max_len = 512) {
    std::string k = std::string("\"") + key + "\"";
    size_t p = body.find(k);
    if (p == std::string::npos) {
        return {};
    }
    p = body.find(':', p + k.size());
    if (p == std::string::npos) {
        return {};
    }
    p = body.find('"', p + 1);
    if (p == std::string::npos) {
        return {};
    }
    std::string out;
    for (size_t i = p + 1; i < body.size() && out.size() < max_len; ++i) {
        char c = body[i];
        if (c == '\\' && i + 1 < body.size()) {
            char next = body[++i];
            if (next == 'n') {
                out += '\n';
            } else if (next == 'r') {
                // skip
            } else if (next == 't') {
                out += '\t';
            } else {
                out += next;
            }
        } else if (c == '"') {
            return out;
        } else {
            out += c;
        }
    }
    return {};
}

std::wstring widen(const std::string &s) {
    if (s.empty()) {
        return {};
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}

std::string narrow_utf8(const std::wstring &w) {
    if (w.empty()) {
        return {};
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t) n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring safe_update_dir() {
    wchar_t base[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, base))) {
        std::wstring d1 = std::wstring(base) + L"\\AirScreen";
        CreateDirectoryW(d1.c_str(), nullptr);
        std::wstring d2 = d1 + L"\\Updates";
        CreateDirectoryW(d2.c_str(), nullptr);
        return d2;
    }
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = std::wstring(tmp) + L"AirScreenUpdate";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

bool fetch_release_json(const std::string &current, UpdateChannel channel, std::string &body) {
    std::wstring agent = L"AirScreen/" + widen(current);
    HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!session) {
        return false;
    }
    WinHttpSetTimeouts(session, 10000, 10000, 10000, 15000);
    bool ok = false;
    const wchar_t *endpoint = (channel == UpdateChannel::Preview)
                                  ? L"/repos/KUnKUN55/airscreen/releases?per_page=1"
                                  : L"/repos/KUnKUN55/airscreen/releases/latest";
    HINTERNET conn = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", endpoint, nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                         : nullptr;
    if (req && WinHttpSendRequest(req, L"Accept: application/vnd.github+json\r\n", (DWORD) -1L,
                                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, len = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            for (;;) {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0 || body.size() > (1u << 20)) {
                    break;
                }
                std::string chunk(avail, '\0');
                DWORD got = 0;
                if (!WinHttpReadData(req, chunk.data(), avail, &got) || got == 0) {
                    break;
                }
                body.append(chunk.data(), got);
            }
            ok = !body.empty();
        } else {
            char msg[64];
            snprintf(msg, sizeof(msg), "GitHub answered HTTP %lu", (unsigned long) status);
            Diagnostics::instance().log(ErrorSeverity::Warning, "update", msg);
        }
    } else {
        char msg[64];
        snprintf(msg, sizeof(msg), "No connection to update server (error %lu)", (unsigned long) GetLastError());
        Diagnostics::instance().log(ErrorSeverity::Info, "update", msg);
    }
    if (req) {
        WinHttpCloseHandle(req);
    }
    if (conn) {
        WinHttpCloseHandle(conn);
    }
    WinHttpCloseHandle(session);
    return ok;
}

bool https_get(const std::wstring &path, std::string *out, HANDLE file, const std::function<void(int)> &progress,
               std::string &err) {
    HINTERNET session = WinHttpOpen(L"AirScreen-Updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        session = WinHttpOpen(L"AirScreen-Updater", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!session) {
        err = "no internet connection";
        return false;
    }
    WinHttpSetTimeouts(session, 15000, 15000, 15000, 30000);
    // Explicitly enforce TLS-only redirects (never downgrade HTTPS to HTTP).
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(session, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    HINTERNET conn = WinHttpConnect(session, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                         : nullptr;
    bool ok = false;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, len = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            wchar_t clen[32] = {};
            DWORD cl = sizeof(clen);
            uint64_t total = 0, got_total = 0;
            if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, clen, &cl,
                                    WINHTTP_NO_HEADER_INDEX)) {
                total = _wcstoui64(clen, nullptr, 10);
            }
            ok = true;
            std::vector<char> buf(64 * 1024);
            int last_pct = -1;
            for (;;) {
                DWORD got = 0;
                if (!WinHttpReadData(req, buf.data(), (DWORD) buf.size(), &got)) {
                    ok = false;
                    err = "the download was interrupted";
                    break;
                }
                if (got == 0) {
                    break;
                }
                got_total += got;
                if (out) {
                    out->append(buf.data(), got);
                    if (out->size() > (1u << 20)) {
                        ok = false;
                        err = "unexpected answer from GitHub";
                        break;
                    }
                }
                if (file != INVALID_HANDLE_VALUE) {
                    DWORD wrote = 0;
                    if (!WriteFile(file, buf.data(), got, &wrote, nullptr) || wrote != got) {
                        ok = false;
                        err = "couldn't save the download (is the disk full?)";
                        break;
                    }
                }
                if (total && progress) {
                    int pct = (int) (got_total * 100 / total);
                    if (pct != last_pct) {
                        last_pct = pct;
                        progress(pct);
                    }
                }
            }
            if (ok && total && got_total != total) {
                ok = false;
                err = "the download was incomplete";
            }
        } else {
            char b[64];
            snprintf(b, sizeof(b), "GitHub answered %lu", (unsigned long) status);
            err = b;
        }
    } else {
        char b[64];
        snprintf(b, sizeof(b), "couldn't reach GitHub (error %lu)", (unsigned long) GetLastError());
        err = b;
    }
    if (req) {
        WinHttpCloseHandle(req);
    }
    if (conn) {
        WinHttpCloseHandle(conn);
    }
    WinHttpCloseHandle(session);
    return ok;
}

std::string sha256_file(const std::wstring &path) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string hex;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        return hex;
    }
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        std::ifstream in(path, std::ios::binary);
        std::vector<char> buf(256 * 1024);
        bool ok = (bool) in;
        while (ok && in) {
            in.read(buf.data(), (std::streamsize) buf.size());
            std::streamsize n = in.gcount();
            if (n > 0 && BCryptHashData(hash, (PUCHAR) buf.data(), (ULONG) n, 0) != 0) {
                ok = false;
            }
        }
        unsigned char digest[32];
        if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
            char b[3];
            for (unsigned char c : digest) {
                snprintf(b, sizeof(b), "%02x", c);
                hex += b;
            }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return hex;
}

} // namespace

bool is_valid_version_string(const std::string &v) {
    if (v.empty() || v.size() > 32) {
        return false;
    }
    bool has_digit = false;
    for (char c : v) {
        if (isdigit((unsigned char) c)) {
            has_digit = true;
        } else if (c != '.') {
            return false;
        }
    }
    return has_digit && v.front() != '.' && v.back() != '.' && v.find("..") == std::string::npos;
}

bool is_trusted_release_url(const std::string &url) {
    const std::string prefix = "https://github.com/KUnKUN55/airscreen/releases/";
    return url.compare(0, prefix.size(), prefix) == 0;
}

std::string parse_sha256_entry(const std::string &sums_text, const std::string &filename) {
    if (filename.empty()) {
        return {};
    }
    size_t pos = 0;
    while (pos < sums_text.size()) {
        size_t eol = sums_text.find('\n', pos);
        std::string line = (eol == std::string::npos) ? sums_text.substr(pos) : sums_text.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        // Standard sha256sum format: "<64-hex>  <filename>" or "<64-hex> *<filename>"
        if (line.size() >= 66) {
            std::string hash = line.substr(0, 64);
            bool all_hex = true;
            for (char &c : hash) {
                if (!isxdigit((unsigned char) c)) {
                    all_hex = false;
                    break;
                }
                c = (char) tolower((unsigned char) c);
            }
            if (all_hex && (line[64] == ' ' || line[64] == '\t')) {
                size_t name_start = 64;
                while (name_start < line.size() && (line[name_start] == ' ' || line[name_start] == '\t' || line[name_start] == '*')) {
                    ++name_start;
                }
                if (line.substr(name_start) == filename) {
                    return hash;
                }
            }
        }
        if (eol == std::string::npos) {
            break;
        }
        pos = eol + 1;
    }
    return {};
}

SignatureCheckResult verify_authenticode_signature(const std::wstring &file_path) {
    SignatureCheckResult res;
    WINTRUST_FILE_INFO fi = {};
    fi.cbStruct = sizeof(fi);
    fi.pcwszFilePath = file_path.c_str();

    WINTRUST_DATA wd = {};
    wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    wd.dwProvFlags = WTD_SAFER_FLAG;

    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    LONG status = WinVerifyTrust(nullptr, &action, &wd);
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &action, &wd);

    if (status == ERROR_SUCCESS) {
        res.signed_valid = true;
        res.summary = "Valid Authenticode signature";
    } else if (status == TRUST_E_NOSIGNATURE) {
        res.signed_valid = false;
        res.summary = "Unsigned installer (verified via SHA-256 checksum over TLS)";
    } else {
        res.signed_valid = false;
        char buf[96];
        snprintf(buf, sizeof(buf), "Signature verification status 0x%08lX", (unsigned long) status);
        res.summary = buf;
    }
    return res;
}

void download_update_async(HWND hwnd, UINT msg, const std::string &version) {
    try {
        std::thread([hwnd, msg, version] {
            auto fail = [&](const std::string &why) {
                Diagnostics::instance().log(ErrorSeverity::Warning, "update", "update download failed: " + why, why);
                auto *s = new std::wstring(widen(why));
                if (!PostMessageW(hwnd, msg, kUpdateFailed, (LPARAM) s)) {
                    delete s;
                }
            };
            if (!is_valid_version_string(version)) {
                fail("unexpected version number");
                return;
            }
            if (!version_newer(version, AIRSCREEN_VERSION)) {
                fail("refused downgrade or duplicate version");
                return;
            }
            std::wstring v = widen(version);
            std::wstring base = L"/KUnKUN55/airscreen/releases/download/v" + v + L"/";
            std::wstring name = L"AirScreen-Setup-" + v + L".exe";
            std::string sums, err;
            if (!https_get(base + L"SHA256SUMS.txt", &sums, INVALID_HANDLE_VALUE, nullptr, err)) {
                fail("checksums: " + err);
                return;
            }
            std::string file_name = narrow_utf8(name);
            std::string want = parse_sha256_entry(sums, file_name);
            if (want.size() != 64) {
                fail("the release has no valid SHA-256 checksum for its installer");
                return;
            }
            std::wstring dir = safe_update_dir();
            std::wstring path = dir + L"\\" + name;
            std::wstring tmp_path = path + L".part";
            HANDLE f = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) {
                fail("couldn't save the download");
                return;
            }
            bool ok = https_get(base + name, nullptr, f,
                                [hwnd, msg](int pct) { PostMessageW(hwnd, msg, (WPARAM) (std::min)(pct, 100), 0); },
                                err);
            CloseHandle(f);
            if (!ok) {
                DeleteFileW(tmp_path.c_str());
                fail("installer: " + err);
                return;
            }
            std::string got = sha256_file(tmp_path);
            if (got != want) {
                DeleteFileW(tmp_path.c_str());
                fail("the installer failed SHA-256 verification and was deleted");
                return;
            }
            if (!MoveFileExW(tmp_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(tmp_path.c_str());
                fail("couldn't finalize the verified installer");
                return;
            }
            SignatureCheckResult sig = verify_authenticode_signature(path);
            Diagnostics::instance().log(ErrorSeverity::Info, "update",
                                        "update verified (" + version + "): " + sig.summary);
            auto *s = new std::wstring(path);
            if (!PostMessageW(hwnd, msg, kUpdateReady, (LPARAM) s)) {
                delete s;
            }
        }).detach();
    } catch (...) {
        Diagnostics::instance().log(ErrorSeverity::Warning, "update", "could not start update download thread");
    }
}

bool run_installer(const std::wstring &path) {
    if (!is_safe_file_path(path)) {
        return false;
    }
    HINSTANCE r = ShellExecuteW(nullptr, L"open", path.c_str(),
                                L"/SILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS", nullptr, SW_SHOWNORMAL);
    return (INT_PTR) r > 32;
}

bool version_newer(const std::string &candidate, const std::string &current) {
    std::vector<int> a = parse_version(candidate), b = parse_version(current);
    if (a.empty()) {
        return false;
    }
    size_t n = (std::max)(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        int x = i < a.size() ? a[i] : 0, y = i < b.size() ? b[i] : 0;
        if (x != y) {
            return x > y;
        }
    }
    return false;
}

void check_for_update_async(HWND hwnd, UINT msg, const std::string &current, UpdateChannel channel) {
    try {
        std::thread([hwnd, msg, current, channel] {
            std::string body;
            if (!fetch_release_json(current, channel, body)) {
                return;
            }
            std::string tag = json_string(body, "tag_name");
            std::string url = json_string(body, "html_url");
            std::string notes = json_string(body, "body", 1024);
            if (!is_trusted_release_url(url)) {
                url = "https://github.com/KUnKUN55/airscreen/releases/latest";
            }
            if (tag.empty() || !version_newer(tag, current)) {
                return;
            }
            std::string v = tag[0] == 'v' || tag[0] == 'V' ? tag.substr(1) : tag;
            if (!is_valid_version_string(v)) {
                return;
            }
            Diagnostics::instance().log(ErrorSeverity::Info, "update", v + " is available");
            auto *payload = new std::wstring(widen(v) + L"\n" + widen(url) + L"\n" + widen(notes));
            if (!IsWindow(hwnd) || !PostMessageW(hwnd, msg, 0, (LPARAM) payload)) {
                delete payload;
            }
        }).detach();
    } catch (...) {
        Diagnostics::instance().log(ErrorSeverity::Warning, "update", "could not start update check thread");
    }
}

} // namespace airscreen
