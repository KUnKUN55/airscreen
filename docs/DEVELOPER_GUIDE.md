# KunkunIce AirScreen — Developer Guide (v2.0.0)

## Prerequisites

- Windows 10/11 (64-bit)
- Visual Studio 2022 with **Desktop development with C++** (MSVC v143+)
- CMake 3.16+
- OpenSSL 1.1.1+ / 3.x / 4.x (`ShiningLight.OpenSSL.Dev` or `OPENSSL_ROOT_DIR`)
- Prebuilt FFmpeg shared MSVC libraries (fetched automatically by `scripts/fetch-deps.ps1` into `third_party/prebuilt/ffmpeg`)

## Building & Testing

### Standard Visual Studio Build (Recommended)
```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
```
This automatically fetches FFmpeg (if missing), configures CMake, builds `build\Release\AirScreen.exe` and `airscreen_tests.exe`, copies required DLLs, and executes `ctest --output-on-failure`.

### NMake / Command-Line Build (from x64 Native Tools Command Prompt)
```cmd
cmake -S . -B build-nmake -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_POLICY_DEFAULT_CMP0141=NEW -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded ^
  -DOPENSSL_ROOT_DIR="C:/Program Files/OpenSSL-Win64"
cmake --build build-nmake
ctest --test-dir build-nmake --output-on-failure -V
```

## Module Map

| Module | Responsibility |
|---|---|
| `src/diagnostics.*` | Centralized thread-safe logger, structured error ring buffer, measured telemetry snapshot, power/quality policy |
| `src/network_monitor.*` | RFC 3550 jitter estimator, bitrate/FPS tracker, stall detection, adaptive audio/video buffering |
| `src/usb_transport.*` | Apple USB PnP (`VID_05AC`) + real `usbmuxd` (`127.0.0.1:27015`) plist discovery & diagnostics |
| `src/device_manager.*` | Centralized multi-transport device registry, isolated sessions, persistent trust allowlist/blocklist |
| `src/receiver.*` | UxPlay AirPlay/RAOP/mDNS session orchestration, trust enforcement, telemetry wiring |
| `src/video.*` | FFmpeg D3D11VA + software decode (`dec_mu_`), D3D11 render (`mu_`), WARP fallback, DXGI device-lost recovery |
| `src/audio.*` | AAC/ALAC decode, WASAPI shared-mode render with adaptive jitter buffer & `AUDCLNT_E_DEVICE_INVALIDATED` recovery |
| `src/loopback.*` | WASAPI Desktop Audio Loopback capture (48 kHz stereo float) with endpoint recovery |
| `src/audio_mixer.*` | OBS-inspired 3-channel mixer (smooth gain, mute/solo, dBFS Peak/RMS meters, Noise Gate, Compressor, Limiter, 3-band EQ) |
| `src/recorder.*` | Crash-safe MP4 (fragmented+remux) & MKV recorder, H.264/HEVC, AAC/PCM, GPU encoder probing, 3-source audio mix |
| `src/streamer.*` | Independent RTMP/RTMPS/SRT FFmpeg live streamer with auto-reconnect + OBS/Virtual Camera probes |
| `src/studio.*`, `src/scene.*` | D3D11 GPU compositor, scene transitions (Cut/Crossfade/FadeBlack/Slide/Zoom), layer crop/rotation, profile serialization |
| `src/annotation.*`, `src/laser.*`, `src/pointer_tools.*` | Live presentation tools: Pen/Highlighter/Arrow/Rect/Circle annotations, Laser Pointer, Magnifier, Spotlight |
| `src/ui.*`, `src/main.cpp` | Minimalist multi-tab dashboard (Light/Dark/System), Privacy Center, Audio Mixer UI, tray & Win32 lifecycle |
| `src/update.*` | GitHub Releases updater (Stable/Preview, user policies, SHA-256 + Authenticode verification, downgrade guard) |
| `tests/airscreen_tests.cpp` | CTest automated unit & integration test suite |
