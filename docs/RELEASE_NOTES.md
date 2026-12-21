# KunkunIce AirScreen v2.0.0 — Release Notes

## Highlights

- **Minimalist Modern Dashboard (Light / Dark / System Theme)**: Clean 8-tab navigation (**Home**, **Devices**, **Studio**, **Recording**, **Streaming**, **Audio**, **Privacy**, **Settings**) with crisp typography, live measured diagnostics, and zero visual clutter.
- **Professional Video Engine Hardening**: Split decoder/render locks eliminate UI & render stalls during video decode; added automatic DXGI device-lost recovery, WARP software fallback, quality profiles (`Performance`, `Balanced`, `High`, `Maximum`), and measured decode/render/present latency telemetry.
- **OBS-Class Audio Engine & Mixer**: Added WASAPI Desktop Audio Loopback capture, automatic WASAPI playback endpoint recovery on device removal, and a 3-channel real-time Audio Mixer (**iPhone/iPad**, **Desktop Audio**, **Microphone**) with Peak/RMS dBFS meters, Mute, Solo, smooth volume ramping, and optional Noise Gate, Compressor, Brickwall Limiter, and 3-band EQ.
- **Upgraded Recording & Independent Live Streaming**: Added **MKV (Matroska)**, **HEVC (H.265)**, **PCM audio**, quality presets, and real GPU encoder probing (`NVENC`, `QSV`, `AMF`, `x264`/`x265`). Added an independent **RTMP / RTMPS / SRT** live streamer with auto-reconnect and key redaction — record and stream simultaneously.
- **Unified Device Manager, Adaptive Network & USB Diagnostics**: Centralized session isolation, device trust allowlist/blocklist (`Strict Trust Mode`), RFC 3550 adaptive network jitter buffering (`Stable` / `Adaptive` / `Low Latency`), and real Apple USB discovery via `usbmuxd` (`127.0.0.1:27015`) + Windows SetupAPI.
- **Studio & Presentation Tools**: Added **Fade to Black**, **Slide Left/Right**, and **Zoom** GPU scene transitions, per-layer source crop & rotation serialization, and a new full-screen **Annotation Overlay** (Pen, Highlighter, Arrow, Rectangle, Circle, Undo, Clear).
- **Security, Privacy Center & Flexible Updates**: Built-in **Privacy Center** with one-click Stop All Captures, atomic `settings.ini` persistence with safe v1.4.x migration, hardened direct `netsh.exe` private/domain firewall rules, path-traversal protection, and user-controlled update channels (`Stable`/`Preview`) and policies (`Auto`/`Ask First`/`Notify`/`Manual`) with SHA-256 + Authenticode inspection.
- **Automated Quality Assurance**: Added a 10-suite CTest unit & integration test suite covering settings migration, security validation, AudioMixer DSP, NetworkAdaptationManager, DeviceManager isolation, and multi-threaded logging.

## Backward Compatibility

All existing v1.4.x `settings.ini` files, `.scenes` profiles, hotkeys, and recordings are preserved automatically. A pre-migration backup (`settings.ini.v1.bak`) is created on first launch.
