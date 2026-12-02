/* Updates: one HTTPS GET of the GitHub "latest release" endpoint on a worker thread to learn whether a newer
 * version is out. Newer releases are required: when the teacher isn't on air, AirScreen downloads that release's
 * installer from this project's own GitHub release, checks its SHA-256 against the release's SHA256SUMS.txt
 * (built and published by GitHub Actions), and only then runs it. */

#include "update.h"
#include "settings.h"

#include <winhttp.h>
#include <bcrypt.h>
#include <shellapi.h>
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

namespace airscreen {
namespace {

std::vector<int> parse_version(const std::string &v) {
    std::vector<int> out;
    size_t i = 0;
    while (i < v.size() && !isdigit((unsigned char) v[i])) {
        ++i; // "v1.3.0"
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

// The string value of `"key": "..."` in a small, well-formed JSON object (GitHub's release record).
std::string json_string(const std::string &body, const char *key) {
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
    for (size_t i = p + 1; i < body.size() && out.size() < 512; ++i) {
        char c = body[i];
        if (c == '\\' && i + 1 < body.size()) {
            out += body[++i];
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

bool fetch_latest(const std::string &current, std::string &body) {
    std::wstring agent = L"AirScreen/" + widen(current);
    HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        // Windows before 8.1 has no automatic proxy type.
        session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!session) {
        return false;
    }
    WinHttpSetTimeouts(session, 10000, 10000, 10000, 15000);
    bool ok = false;
    HINTERNET conn = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", L"/repos/KUnKUN55/airscreen/releases/latest", nullptr,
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
            snprintf(msg, sizeof(msg), "update check: GitHub answered %lu", (unsigned long) status);
            append_log(msg);
        }
    } else {
        char msg[64];
        snprintf(msg, sizeof(msg), "update check: no connection (error %lu)", (unsigned long) GetLastError());
        append_log(msg);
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

// GET https://github.com<path> (following GitHub's redirect to its download host), into `out` or a file.
// `progress` gets the percent done when the size is known.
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
    // Redirects are followed, but never from HTTPS down to plain HTTP (WinHTTP's default policy).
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

// Lower-case hex SHA-256 of a file, empty on failure.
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

void download_update_async(HWND hwnd, UINT msg, const std::string &version) {
    try {
        std::thread([hwnd, msg, version] {
            auto fail = [&](const std::string &why) {
                append_log(("update download failed: " + why).c_str());
                auto *s = new std::wstring(widen(why));
                if (!PostMessageW(hwnd, msg, kUpdateFailed, (LPARAM) s)) {
                    delete s;
                }
            };
            // Only digits and dots: the version goes into a URL and a file name.
            for (char c : version) {
                if (!isdigit((unsigned char) c) && c != '.') {
                    fail("unexpected version number");
                    return;
                }
            }
            std::wstring v = widen(version);
            std::wstring base = L"/KUnKUN55/airscreen/releases/download/v" + v + L"/";
            std::wstring name = L"AirScreen-Setup-" + v + L".exe";
            std::string sums, err;
            if (!https_get(base + L"SHA256SUMS.txt", &sums, INVALID_HANDLE_VALUE, nullptr, err)) {
                fail("checksums: " + err);
                return;
            }
            // "<64 hex>  AirScreen-Setup-1.4.0.exe"
            std::string want, file_name(name.begin(), name.end());
            size_t at = sums.find(file_name);
            if (at != std::string::npos) {
                size_t line = sums.rfind('\n', at);
                line = line == std::string::npos ? 0 : line + 1;
                want = sums.substr(line, 64);
            }
            if (want.size() != 64) {
                fail("the release has no checksum for its installer");
                return;
            }
            for (auto &c : want) {
                c = (char) tolower((unsigned char) c);
            }
            wchar_t tmp[MAX_PATH];
            GetTempPathW(MAX_PATH, tmp);
            std::wstring dir = std::wstring(tmp) + L"AirScreenUpdate";
            CreateDirectoryW(dir.c_str(), nullptr);
            std::wstring path = dir + L"\\" + name;
            HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) {
                fail("couldn't save the download");
                return;
            }
            bool ok = https_get(base + name, nullptr, f,
                                [hwnd, msg](int pct) { PostMessageW(hwnd, msg, (WPARAM) (std::min)(pct, 100), 0); },
                                err);
            CloseHandle(f);
            if (!ok) {
                DeleteFileW(path.c_str());
                fail("installer: " + err);
                return;
            }
            std::string got = sha256_file(path);
            if (got != want) {
                DeleteFileW(path.c_str());
                fail("the installer didn't match its published checksum, so it wasn't run");
                return;
            }
            append_log(("update downloaded and verified: " + version).c_str());
            auto *s = new std::wstring(path);
            if (!PostMessageW(hwnd, msg, kUpdateReady, (LPARAM) s)) {
                delete s;
            }
        }).detach();
    } catch (...) {
        append_log("update download: could not start a thread");
    }
}

bool run_installer(const std::wstring &path) {
    // Silent: no wizard pages. It closes AirScreen if still running, installs over it (settings, scenes and clips
    // live in %APPDATA% and Videos, so nothing is lost) and starts the new version.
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

void check_for_update_async(HWND hwnd, UINT msg, const std::string &current) {
    try {
        std::thread([hwnd, msg, current] {
            std::string body;
            if (!fetch_latest(current, body)) {
                return;
            }
            std::string tag = json_string(body, "tag_name");
            std::string url = json_string(body, "html_url");
            // Only ever point at this project's own release pages.
            const std::string prefix = "https://github.com/KUnKUN55/airscreen/releases/";
            if (url.compare(0, prefix.size(), prefix) != 0) {
                url = "https://github.com/KUnKUN55/airscreen/releases/latest";
            }
            if (tag.empty() || !version_newer(tag, current)) {
                return;
            }
            std::string v = tag[0] == 'v' || tag[0] == 'V' ? tag.substr(1) : tag;
            append_log(("update check: " + v + " is available").c_str());
            auto *payload = new std::wstring(widen(v) + L"\n" + widen(url));
            if (!IsWindow(hwnd) || !PostMessageW(hwnd, msg, 0, (LPARAM) payload)) {
                delete payload;
            }
        }).detach();
    } catch (...) {
        append_log("update check: could not start a thread");
    }
}

} // namespace airscreen
