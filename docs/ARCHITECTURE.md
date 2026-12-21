# KunkunIce AirScreen — System Architecture (v2.0.0)

## 1. High-Level Platform Architecture

AirScreen v2.0.0 unifies five core capabilities on a coherent native Windows C++17/C++20 media architecture (Direct3D 11 + WASAPI + FFmpeg + UxPlay + Windows.Graphics.Capture):

1. **Screen Mirroring** (`src/receiver.*`, `src/usb_transport.*`, `src/device_manager.*`, `src/network_monitor.*`)
2. **Computer Capture** (`src/capture.*`)
3. **Studio & GPU Compositor** (`src/scene.*`, `src/studio.*`, `src/editor.*`, `src/control.*`, `src/annotation.*`, `src/laser.*`, `src/pointer_tools.*`, `src/classroom.*`)
4. **Recording & Streaming** (`src/recorder.*`, `src/streamer.*`, `src/audio_mixer.*`, `src/loopback.*`, `src/mic.*`)
5. **Diagnostics, Security & Updates** (`src/diagnostics.*`, `src/settings.*`, `src/update.*`, `src/ui.*`)

```
┌─────────────────────────────────────────────────────────────────────────┐
│                       UI / Control Surface (Win32)                      │
│  Main Dashboard (ui.cpp) · ControlPanel · SceneEditor · Pointer Tools   │
└───────────────┬─────────────────────────────┬───────────────────────────┘
                │                             │
                ▼                             ▼
┌───────────────────────────────┐   ┌─────────────────────────────────────┐
│ DeviceManager & Transports    │   │ Studio GPU Compositor (D3D11)       │
│ • AirPlay (UxPlay RAOP/mDNS)  │   │ • 16:9 Canvas (1080p/1440p/4K)      │
│ • USB (usbmuxd + SetupAPI)    │   │ • Transitions (Cut/Fade/Slide/Zoom) │
│ • NetworkAdaptationManager    │   │ • Layer Crop, Blur, Shadows, Text   │
└──────────┬────────────────────┘   └──────┬──────────────────┬───────────┘
           │                               │                  │
           ▼                               ▼                  ▼
┌───────────────────────────────┐   ┌─────────────┐    ┌─────────────────┐
│ VideoPipeline (D3D11VA + SW)  │   │ Recorder    │    │ Streamer        │
│ • Split dec_mu_ / mu_ locks   │   │ MP4 / MKV   │    │ RTMP/RTMPS/SRT  │
│ • DXGI Device-Lost Recovery   │   │ H.264/HEVC  │    │ Independent     │
│ • Quality Profiles & Metrics  │   │ NVENC/QSV/  │    │ Auto-Reconnect  │
└───────────────────────────────┘   │ AMF/x264    │    └─────────────────┘
                                    └──────▲──────┘
┌──────────────────────────────────────────┴──────────────────────────────┐
│ Centralized Audio Engine (48 kHz Stereo Float)                          │
│ • AudioPipeline (WASAPI Render + Auto Device-Invalidation Recovery)     │
│ • LoopbackCapture (WASAPI Desktop Loopback) · MicCapture (WASAPI Mic)   │
│ • AudioMixer (Smooth Gain, Mute/Solo, Peak/RMS Meters, Gate/Comp/Lim/EQ)│
└─────────────────────────────────────────────────────────────────────────┘
```

## 2. Thread Ownership & Locking Rules

| Thread | Owned Subsystem | Lock Discipline |
|---|---|---|
| UI Thread (`wWinMain`) | Win32 windows, `ShellUi`, `ControlPanel`, `SceneEditor`, `LaserPointer`, `AnnotationOverlay`, `Magnifier`, `Spotlight` | Never blocks on decode, encoding, disk I/O, or network probes. |
| UxPlay Network Threads | `Receiver` callbacks (`on_video`, `on_audio`, `on_client_request`) | Enqueues packets into bounded `VideoPipeline::q_` (`kMaxQueued=240`) and `AudioPipeline` ring buffer. |
| Video Decode Thread | `VideoPipeline::decode_loop()` | Holds `dec_mu_` during FFmpeg decode; acquires `mu_` **only** for fast NV12 GPU upload. Invokes `first_frame_fn_` outside all locks. |
| Video Render Thread | `VideoPipeline::render_loop()` | Holds `mu_` during D3D11 compositing & `Present`. Queues async GPU staging copies to `Recorder` & `Streamer`. |
| WGC Capture Thread | `ScreenCapture` (`Windows.Graphics.Capture`) | Frame rate limited before acquiring `mu_` to copy BGRA texture. `capture_.stop()` is always called outside `mu_`. |
| WASAPI Render Thread | `AudioPipeline::render_thread()` | MMCSS `"Pro Audio"` priority; auto-recovers on `AUDCLNT_E_DEVICE_INVALIDATED`. |
| Mic & Loopback Threads | `MicCapture` / `LoopbackCapture` | MMCSS `"Audio"` priority; pushes 48 kHz stereo float chunks stamped with QPC local time. |
| Recorder Writer Thread | `Recorder::writer_loop()` | Owns FFmpeg muxer/encoders (`Out*`), polls staging `Map(DO_NOT_WAIT)` without blocking render thread. |
| Streamer Worker Thread | `Streamer::worker_loop()` | Independent FFmpeg RTMP/RTMPS/SRT muxer & encoder with exponential-backoff reconnect. |
| USB Watch Thread | `UsbTransport::watch_loop()` | Polls usbmuxd (`127.0.0.1:27015`, 150ms timeout) + SetupAPI every 3s; zero UI blocking. |

## 3. GPU & Audio Clock Ownership

- **GPU Device Ownership**: `VideoPipeline` owns the single `ID3D11Device` (`ID3D11Multithread` enabled) with hardware-first initialization and automatic WARP software fallback. `Recorder` and `Streamer` hold `AddRef()`'d `ID3D11DeviceContext*` references released deterministically on shutdown. On `DXGI_ERROR_DEVICE_REMOVED` / `DXGI_ERROR_DEVICE_RESET`, `VideoPipeline::recover_device_locked()` rebuilds device, swapchains, shaders, and Studio targets.
- **Unified Local Recording Clock**: All recording & streaming video frames, microphone samples, and WASAPI desktop loopback samples are stamped on the Windows `QueryPerformanceCounter` (QPC) monotonic clock. AirPlay audio NTP timestamps are mapped onto QPC via a 2-second windowed minimum offset (`Recorder::note_clock()`), preventing long-recording drift.

## 4. Technical Evaluation of RayrenSX/iPhoneMirror Reference

As requested, `RayrenSX/iPhoneMirror` was studied as an architectural reference:
- **Adopted/Adapted Concepts**:
  - Unified multi-transport `DeviceManager` separating wireless (AirPlay) and USB discovery without duplicating the video/audio rendering pipeline.
  - Real `usbmuxd` (`127.0.0.1:27015`) plist discovery using our existing `libplist` + Windows SetupAPI VID `0x05AC` fallback diagnostics.
  - Lazy GPU-to-CPU NV12 staging exports feeding independent Recording (MP4/MKV) and Streaming (RTMP/RTMPS/SRT) workers.
  - Honest Windows 11 `MFCreateVirtualCamera` API probing and OBS WebSocket reachability checks.
- **Intentionally Not Copied**:
  - Multi-language C#/WPF + Python PyInstaller bridge (`iUsbBridge`) — unnecessary process/runtime bloat for AirScreen's lean native C++ architecture.
  - Bundling/installing third-party `libusb0`/`libusb-1.0` kernel filter drivers for Apple's undocumented QuickTime USB (`0xFF/0x2A`) interface — requires elevated driver replacement that can disrupt Apple Mobile Device drivers; documented transparently as an experimental external-driver requirement while keeping AirPlay wireless mirroring zero-driver and rock-solid.
