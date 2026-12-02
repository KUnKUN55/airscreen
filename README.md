<p align="center">
  <img src="src/app/logo.png" width="96" alt="AirScreen logo">
</p>

<h1 align="center">AirScreen: Free AirPlay Receiver for Windows</h1>

<p align="center">
  Mirror your iPhone to a Windows PC over AirPlay. No Apple TV, no cables, no app to install on the iPhone. Free and open source.
</p>

<p align="center">
<a href="https://diestro.dev/tools/airscreen/"><strong>Setup guide and download: diestro.dev/tools/airscreen</strong></a>
</p>

<p align="center">
  <a href="https://buymeacoffee.com/donerfolk"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" height="40" alt="Buy Me A Coffee"></a>
</p>

---

AirScreen turns a Windows PC into a wireless AirPlay receiver. Your iPhone lists it under **Control Center → Screen Mirroring**, just like an Apple TV, without needing one. Video and audio play in a resizable window or full screen, with no app to install on the iPhone.

## Features

- Shows up as a Screen Mirroring target, no app needed on the iPhone
- Hardware-accelerated H.264 decoding (Direct3D 11)
- Audio plays through your default Windows output device
- Rename the receiver, require a pairing PIN, keep the window on top, fill the screen or letterbox
- Light and dark idle screen in a clean clinical style (white paper, navy ink, an ECG-paper strip)
- No title bar by default, so sharing the AirScreen window in Zoom, Teams or Meet shows only the picture. Drag any empty part to move it, the edges to resize, double-click for full screen, right-click for the menu (Show title bar brings it back)
- Closing the window quits AirScreen; settings are also in the tray icon menu
- Optional Start with Windows: waits in the system tray, ready to mirror to
- Keeps everyone on the latest version: from 1.4.0 on, a newer release is required. AirScreen asks GitHub for the latest release twice a day; when one is out it waits until nothing is on air or recording, then offers **Update now** (or quit). The installer is downloaded from this project's GitHub release, checked against the release's `SHA256SUMS.txt`, and run silently; AirScreen starts again by itself with settings, scenes and recordings kept

## Requirements

- Windows 10 or 11, 64-bit
- iOS 9.3 or later. Earlier versions speak an older AirPlay protocol that AirScreen doesn't implement, so they won't see the PC at all.
- iPhone and PC on the same network. Guest networks and routers with client isolation will hide the PC.

AirScreen is tested with iPhone. iPad and Mac use the same protocol and may work, but are untested.

## Install

Download the latest installer from [Releases](https://github.com/KUnKUN55/airscreen/releases), or [build from source](#building-from-source).

Every release is built from this repository by [GitHub Actions](https://github.com/KUnKUN55/airscreen/actions), with SHA-256 checksums in `SHA256SUMS.txt`.

The installer isn't code-signed yet, so Windows SmartScreen may show "Windows protected your PC". Click **More info → Run anyway**.

## Usage

1. Start AirScreen. If Windows Firewall asks, allow access on private networks.
2. On your iPhone, open **Control Center → Screen Mirroring** and pick **AirScreen**.
3. If a PIN appears on the PC, enter it on the iPhone.

To stop, end mirroring on the iPhone. Close the window to quit AirScreen. Right-click the window or the tray icon for settings.

## Teaching studio

For online classes and tutoring, AirScreen can compose what students see from the iPad, this PC's screen, text and logos, and switch between layouts while you teach. Share the AirScreen window in Zoom, Teams or Meet (or record it), and control it from a small panel that stays out of the way.

- **Teaching controls** (Ctrl+T, or right-click → Teaching controls): what's on air, the scenes, quick buttons (iPad / Computer / Both / Text by default) and recording with pause. Closing the panel never stops sharing or recording. It can stay on top, shrink to a compact view, and is kept out of screen captures, so sharing a whole display doesn't show your controls.
- **Computer screen**: press **Computer…** to share a whole display or a single app window. A preview is shown first, and you're warned when you pick a whole display. Windows outlines whatever is being captured. If the window closes, AirScreen says so and carries on.
- **Scenes**: six samples to start from (iPad Teaching, Computer Presentation, Dual Screen, Title & Teaching, Minimal, Break). **Edit scenes** opens the editor: add iPad or computer screens, text, pictures and frames; drag and resize them on the live preview with snapping guides; set opacity, order and lock per layer. Text supports Thai and English, wraps and shrinks to fit, with a background that can be solid, outline, translucent, frosted (blurs only what's behind the box), or a gradient. **+ Add → Shape** adds rectangles, circles, arrows, stars, hearts, check marks, crosses and speech bubbles (fill and outline colours of your own); **+ Add → Sticker** adds ready-made ones and badges such as "สำคัญ!" or "ออกสอบ!". Drop picture files on the editor, or press Ctrl+V to paste a picture. **Undo / Redo** (Ctrl+Z, Ctrl+Y) take back any edit, including a deleted layer or scene.
- **Magnifier** (Zoom button, or Ctrl+Alt+Z in any app): a round lens beside the pointer shows what's under it at 150–400% (Ctrl+Alt+wheel changes it). Or turn on ⋯ → Classroom tools → *Hold the wheel button to zoom*, and the lens shows only while the middle mouse button is held.
- **Spotlight** (Ctrl+Alt+D in any app): drag around a question or a cell and the rest of that display darkens; clicks go through to your apps. Press it again to light everything.
- **Countdown timer** (Timer button, or Ctrl+Alt+K): "ทำแบบฝึกหัด 3:00" in a corner of what's on air, amber for the last ten seconds, with a chime when time is up. ⋯ → Classroom tools adds a minute.
- **Waiting room** (Waiting button, or Ctrl+Alt+W): "เริ่มคาบในอีก 5:00" over a title card or any scene, with background music (a sound file that loops and fades out, or a link opened in the browser). When time is up, or you press **Start class**, it goes to the scene you chose. Kept per teaching profile.
- **Laser pointer** (the **Laser** button on the home screen and in the teaching controls, or Ctrl+Alt+L): a glowing dot with a short trail follows the mouse on every display, so you can point at things while you teach. Clicks go straight through it. Students see it when a whole display is shared, in AirScreen's computer screen or directly from Zoom, Teams or Meet (when you share one app window, share it through AirScreen's **Computer…** and AirScreen paints the laser into it; a window shared straight from Zoom, Teams or Meet can't show it). Pick red, green, blue or yellow and the size under ⋯ → Laser pointer.
- **Freeze** (Ctrl+Alt+F, or the Freeze picture button): what students see, and what is recorded, holds still on the current picture while you open something else or look something up. Your voice carries on live and into the recording. Press it again to go live.
- **Record this PC without sharing**: press Record with no iPad and nothing shared, pick a screen or window, and recording starts straight away.
- **Naming clips**: before recording, AirScreen asks for the subject and lesson topic (the file becomes e.g. `Mathematics - Fractions - 2026-12-02 14.05.mp4`) and the folder, and shows how many hours of recording the drive has room for. Turn the question off in the same window; the folder is under Settings → Save recordings in….
- **Safe recordings**: AirScreen warns when the disk has about a quarter of an hour left and, with about a minute left, stops and saves the clip before the disk fills. A clip cut short by a crash or power cut is turned into a playable MP4 the next time AirScreen starts. While anything is on air or recording, the PC and its display stay awake.
- **Open studio** (the navy button on the home screen, or right-click → Open studio): the studio picture comes up with nothing shared, so you can show scenes, text and title cards, record, and add the iPad or a screen whenever you like. Esc or right-click → Back to home returns.
- **Preview**: see a scene before putting it on air, the output itself, or one screen as it arrives. Edits to the scene on air show at once, or wait for **Apply** if you prefer.
- **Profiles**: keep a set of scenes and saved text per subject (Teaching settings → Profiles). Everything is saved automatically to `%APPDATA%\AirScreen\profiles`.
- **Shortcuts**: Ctrl+Alt with a digit or letter (scenes, iPad, Computer, Both, text, panel, record). They work in AirScreen's windows, and in every app if you turn that on in Teaching settings. Start with `--teach` to open the controls straight away.

Recording uses the same composed picture students see, so scene changes go into one continuous file, and pauses leave no gap.

## Troubleshooting

**AirScreen doesn't appear on the iPhone**
- Make sure both devices are on the same Wi-Fi network (not a guest network).
- Turn off any VPN on the PC or the iPhone.
- Right-click the tray icon → **Allow through firewall**.

**Stuttering or delay.** Use 5 GHz Wi-Fi or connect the PC by Ethernet. Other devices streaming on the same network can add delay.

**No sound.** Check the default playback device in Windows sound settings. Apps that take exclusive control of the device can block AirScreen.

**Black window after connecting.** Stop mirroring and connect again. If it keeps happening, right-click the tray icon → **Open log file** and include the log in a [bug report](https://github.com/KUnKUN55/airscreen/issues).

Settings, pairing keys and the log live in `%APPDATA%\AirScreen`.

## Building from source

Requires Visual Studio 2022 with the *Desktop development with C++* workload.

```powershell
winget install Kitware.CMake
winget install ShiningLight.OpenSSL.Dev
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
```

`build.ps1` downloads FFmpeg into `third_party\prebuilt`, configures CMake and builds `build\Release\AirScreen.exe` with the required DLLs next to it. OpenSSL is found through `OPENSSL_ROOT_DIR`, the Shining Light install location, or vcpkg.

To build an installer, run [Inno Setup](https://jrsoftware.org/isinfo.php)'s `iscc` on `scripts\airscreen.iss` after a Release build. Pass `/DCrtDir=` pointing at the `x64\Microsoft.VC143.CRT` folder of your Visual Studio redistributables so the C++ runtime ships with the app.

### Project layout

| Path | Contents |
|---|---|
| `src/receiver.cpp` | AirPlay session handling on top of UxPlay |
| `src/video.cpp` | FFmpeg decoding and Direct3D 11 presentation |
| `src/audio.cpp` | AAC/ALAC decoding and WASAPI playback |
| `src/main.cpp`, `src/ui.cpp` | Window, tray menu and idle screen |
| `src/scene.cpp`, `src/studio.cpp` | Teaching scenes and profiles; the GPU compositor that draws them |
| `src/capture.cpp` | Computer screen capture (Windows.Graphics.Capture) |
| `src/laser.cpp` | On-screen laser pointer |
| `src/pointer_tools.cpp` | Magnifier and spotlight |
| `src/classroom.cpp` | Recording name and disk space, countdown timer, waiting room and its music |
| `src/update.cpp` | Required updates: release check, verified download, silent install |
| `src/control.cpp`, `src/editor.cpp`, `src/dialogs.cpp` | Teaching control panel, scene editor and preview, settings |
| `src/settings.cpp` | Settings file, firewall rule, log |
| `third_party/uxplay` | AirPlay protocol stack (RAOP, mirroring, mDNS) |
| `third_party/libplist` | Property list parsing |

## FAQ

**Is AirScreen free?** Yes, completely free and open source (GPL-3.0).

**Do I need an Apple TV?** No. AirScreen replaces an Apple TV for screen mirroring to your Windows PC.

**Do I need to install anything on my iPhone?** No. Use the built-in Screen Mirroring in Control Center. AirScreen shows up automatically on the same Wi-Fi network.

**Does it work with iPad or Mac?** iPad and Mac use the same AirPlay protocol and generally work, though they are untested.

**Does it work wirelessly?** Yes, entirely over Wi-Fi. Both devices must be on the same network (not a guest network).

## Credits

AirScreen's protocol support comes from [UxPlay](https://github.com/FDH2/UxPlay) and the projects it builds on (RPiPlay, shairplay, playfair). It also uses [FFmpeg](https://ffmpeg.org/), [OpenSSL](https://www.openssl.org/), [libplist](https://github.com/libimobiledevice/libplist) and llhttp.

AirScreen is not affiliated with Apple. AirPlay and iPhone are trademarks of Apple Inc.

## License

[GPL-3.0](LICENSE). Third-party licenses are listed in [NOTICE](NOTICE).
