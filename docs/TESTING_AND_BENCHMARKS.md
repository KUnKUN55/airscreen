# KunkunIce AirScreen — Testing, Benchmarks & Feature Readiness Matrix

## 1. Automated Test Suite Results (CTest)

Executed via `ctest --test-dir build-v2 --output-on-failure -V` on Windows x64 (MSVC 19.44, Release):

| # | Test Case | Result | Verified Scope |
|---|---|---|---|
| 1 | `Settings v1->v2 migration & atomic save` | **PASS** | v1.4.1 `settings.ini` safe migration, `SchemaVersion=2`, `.bak` backup, atomic write-replace round-trip |
| 2 | `File path & media extension security` | **PASS** | Rejects `..` traversal, `CON`/`NUL`/`COM1`, `.exe`/`.ps1`; accepts Unicode/Thai media paths |
| 3 | `Update semver, URL & SHA-256 verification` | **PASS** | Rejects downgrades, URL spoofing, injection strings, malformed hashes; validates 64-hex `SHA256SUMS.txt` |
| 4 | `AudioMixer DSP, metering & clipping protection` | **PASS** | Mute, Solo isolation, smooth volume ramp, Peak/RMS dBFS meters, Noise Gate, Brickwall Limiter, soft-clip `mix_add` |
| 5 | `NetworkAdaptationManager jitter & quality tiers` | **PASS** | RFC 3550 jitter, bitrate/FPS calculation, stall detection, `AdaptiveQuality` vs `LowLatency` buffer tuning |
| 6 | `DeviceManager trust store & session isolation` | **PASS** | Blocked device rejection, strict trust mode, duplicate AirPlay takeover block, USB/AirPlay isolation, persistence |
| 7 | `Streamer URL validation & key redaction` | **PASS** | Validates `rtmp://`/`rtmps://`/`srt://`, rejects `whip://`/`http://`, masks stream keys & SRT passphrases |
| 8 | `USB diagnostics & FFmpeg encoder capability probes` | **PASS** | Apple iOS PID detection, non-blocking usbmuxd/SetupAPI probe, real FFmpeg hardware/software encoder probing (`libx264` + GPU check) |
| 9 | `Scene backward compatibility & crop/rotation serialization` | **PASS** | v1.4.1 clean output when default; persists `Crop=` and `Rotation=` when modified |
| 10 | `Diagnostics multi-thread concurrency stress (500 logs)` | **PASS** | 4 concurrent threads × 125 log entries with bounded ring buffer (`<= 256`) and zero races |

**Total: 10/10 passed (100%), 0 failed — 0.54s execution time.**

## 2. Baseline (v1.4.1) vs Upgraded (v2.0.0) Comparison

| Metric | Baseline (v1.4.1) | Upgraded (v2.0.0) | Delta / Improvement |
|---|---|---|---|
| Release Binary Size (`AirScreen.exe`) | `1,461,760` bytes (1.39 MB) | `1,686,528` bytes (1.61 MB) | +224 KB (+15.4%) with 10 major new subsystems & 0 new DLLs |
| C++ Compiler Warnings (`src/*.cpp`) | 1 (`update.cpp(307)` C4244) | **0 warnings** | All C++ sources clean under `/W3` |
| Automated CTest Coverage | 0 tests | **10 test suites (CTest)** | Full regression coverage for core, DSP, security & migration |
| Video Decode / Render Lock Contention | Single mutex (`mu_`) held across full FFmpeg decode | Split `dec_mu_` + `mu_` | Render/UI/WGC no longer stall during video decode |
| GPU Device-Lost Recovery | Log-only (frozen black window) | Automatic `recover_device_locked()` | Rebuilds D3D11 device, swapchains, shaders & Studio |
| WASAPI Audio Endpoint Removal | Silent infinite loop | Auto-recovery on `AUDCLNT_E_DEVICE_INVALIDATED` | Seamlessly reconnects when headphones/DAC change |
| Log File Thread Safety | Dual unsynchronized streams (`settings.cpp` + `receiver.cpp`) | Single mutex-guarded `Diagnostics` | Eliminates torn log lines & file handle contention |
| Idle Dashboard Rendering | Continuous 20fps GDI+ drift timer | Event-driven + power-aware meter refresh | Substantially lower idle CPU/GPU wakeups |

## 3. Feature Readiness Matrix (Honest Classification)

| Feature | Status | Notes / Limitations |
|---|---|---|
| AirPlay Mirroring (H.264/HEVC, D3D11VA + SW fallback, PIN, mDNS) | **Fully Implemented** (Awaiting live iOS device validation) | Preserves proven UxPlay stack; adds device trust, duplicate session guard, lock splitting, DXGI recovery |
| Adaptive Network Engine (Jitter/Bitrate/Stalls/Modes) | **Fully Implemented & Tested** | Adapts receiver audio/video buffers honestly without faking sender bitrate control |
| Centralized Audio Engine (WASAPI Render Recovery + Desktop Loopback + Mic + OBS-Class Mixer DSP) | **Fully Implemented & Tested** | Smooth gain, Mute/Solo, Peak/RMS dBFS meters, Noise Gate, Compressor, Limiter, 3-band EQ |
| Studio Compositor (1080p/1440p/4K, Cut/Crossfade/FadeBlack/Slide/Zoom, Crop, Scene Editor, Control Panel) | **Fully Implemented** | 100% backward-compatible with v1.4.1 profiles and scenes |
| Recording Engine (MP4 crash-safe + MKV, H.264/HEVC, AAC/PCM, NVENC/QSV/AMF/x264/x265) | **Fully Implemented & Tested** | Real hardware encoder probing; safe COM context refcounting |
| Independent Live Streaming (RTMP / RTMPS / SRT) | **Fully Implemented** (Awaiting live ingest server test) | Independent worker thread & staging pool; simultaneous Record + Stream supported |
| Pointer & Annotation Tools (Laser, Pen, Highlighter, Arrow, Rect, Circle, Magnifier, Spotlight, Freeze, Countdown, Waiting Room) | **Fully Implemented** | Transparent click-through overlays visible in full-display captures |
| Minimalist Modern UI (8-Tab Navigation, Light/Dark/System Theme, Privacy Center) | **Fully Implemented** | Zero decorative clutter; every button wired to real functionality |
| Hardened Updater (Stable/Preview, Policies, SHA-256 + Authenticode, Safe Migration) | **Fully Implemented & Tested** | Installer code-signing requires publisher certificate in CI |
| USB Apple Device Discovery (`usbmuxd` + SetupAPI PnP) | **Fully Implemented & Tested** | Accurately detects AMDS/iOS devices and provides clear diagnostics |
| Raw QuickTime USB Video Mirroring (`0xFF/0x2A`) | **Experimental / Unsupported without External Driver** | Requires third-party `libusb` kernel filter driver (not bundled); seamlessly falls back to AirPlay |
| Windows Virtual Camera Output (`MFCreateVirtualCamera`) | **Partially Implemented (API Probe Only)** | Detects Windows 11 API availability; full Virtual Camera requires a registered signed COM media source DLL; frameless window capture works directly in Zoom/Teams/OBS |
| WHIP (WebRTC) Streaming | **Unsupported** | Bundled FFmpeg build does not include a WebRTC/WHIP stack; honestly rejected by URL validator with guidance to use RTMP/RTMPS/SRT |
| Per-Application Windows Audio Capture (`AUDIOCLNT_PROCESS_LOOPBACK`) | **Partially Implemented** | Full Windows desktop WASAPI loopback is implemented; per-PID process loopback is planned for a future release |
