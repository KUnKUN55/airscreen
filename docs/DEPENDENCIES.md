# KunkunIce AirScreen — Dependency Inventory & Management

## 1. Application-Managed Dependencies

| Component | Current Version | Source / Location | License | Purpose |
|---|---|---|---|---|
| **FFmpeg** (`libavcodec`, `libavformat`, `libavutil`, `libswresample`, `libswscale`) | `N-128100` (avcodec 63, avformat 63, avutil 61, swresample 7) | `third_party/prebuilt/ffmpeg` (BtbN GPL shared builds) | GPL-3.0 | H.264/HEVC D3D11VA & SW decoding, NVENC/QSV/AMF/x264/x265 encoding, MP4/MKV/FLV/MPEGTS muxing, RTMP/RTMPS/SRT streaming |
| **UxPlay** (`raop`, `dnssd`, `playfair`, `mdnsd`) | Vendored snapshot | `third_party/uxplay` | GPL-3.0 | AirPlay / RAOP screen mirroring & audio receiver stack + mDNS |
| **llhttp** | Vendored with UxPlay | `third_party/uxplay/lib/llhttp` | MIT | HTTP/RTSP parser for AirPlay control connections |
| **libplist** | Vendored static build (`PLIST_230`) | `third_party/libplist` | LGPL-2.1 | Binary & XML property list parsing (AirPlay + usbmuxd) |
| **OpenSSL** (`libcrypto`) | 3.x / 4.x (`>= 1.1.1` required, verified with 4.1.0) | System / Shining Light OpenSSL-Win64 | Apache-2.0 | FairPlay / SRP / Ed25519 / AES-CTR cryptography for AirPlay |
| **Windows SDK / C++/WinRT** | Windows 10/11 SDK (`10.0.26100.0`) | System / MSVC 19.44 | Proprietary (OS SDK) | D3D11, DXGI, WASAPI, Windows.Graphics.Capture, WinHTTP, BCrypt, WinTrust, SetupAPI |

## 2. Dependency Update Policy

1. **Controlled Release Updates Only**: AirScreen never hot-swaps DLLs while running and never updates external third-party Windows apps.
2. **Pre-Upgrade Checklist**:
   - Check upstream CVE / security advisories (especially OpenSSL, FFmpeg, libplist).
   - Verify license compatibility with AirScreen's GPL-3.0 license.
   - Verify ABI/API compatibility (FFmpeg `avcodec`/`avformat` major versions, `scripts/airscreen.iss` DLL patterns).
   - Run full Release build + `ctest --output-on-failure` before shipping.
   - Publish verified `SHA256SUMS.txt` alongside the Inno Setup installer via GitHub Actions.
