# KunkunIce AirScreen — Security & Privacy Hardening

## 1. Device & Session Security

- **Pairing PIN**: Optional PIN authorization enforced during AirPlay session setup (`RequirePin`).
- **Device Trust & Allowlist/Blocklist**: `DeviceManager` (`src/device_manager.*`) maintains a persistent trust store (`%APPDATA%\AirScreen\trusted_devices.ini`). Explicitly blocked devices are rejected in `Receiver::on_client_request` (`*admit = false`). Optional **Strict Trust Mode** rejects unknown devices until trusted.
- **Duplicate Session Isolation**: While an AirPlay device is actively streaming, concurrent AirPlay takeover attempts from another device ID are rejected cleanly without disrupting the live session.

## 2. Network Security

- **Local-Network Scope**: Windows Firewall rules added by AirScreen (`ensure_firewall_rule()` and `scripts/airscreen.iss`) are scoped to `profile=private,domain` rather than `profile=any` (public untrusted networks).
- **Command-Injection Hardening**: `ensure_firewall_rule()` invokes `netsh.exe` directly via `ShellExecuteExW` after validating the executable path contains no quote or shell metacharacters (eliminating the previous `cmd.exe /c` intermediary).
- **Stream Credential Protection**: `Streamer::redact_url()` masks RTMP/RTMPS stream keys and SRT passphrases before displaying in UI or writing to logs.

## 3. File & Path Safety

- **Atomic Configuration Persistence**: `save_settings()` and `save_profile()` write to a `.tmp` file, flush, retain a `.bak` backup, and swap atomically via `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)`.
- **Path Traversal & Reserved Name Protection**: `is_safe_file_path()` rejects `..` traversal segments, control characters, and Windows reserved device names (`CON`, `PRN`, `AUX`, `NUL`, `COM1..9`, `LPT1..9`). `is_safe_media_extension()` restricts imported media to known safe media/image extensions and never executes imported content.

## 4. Update Security

- **TLS-Only Transport**: All GitHub API and download requests use `WINHTTP_FLAG_SECURE` with `WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP`.
- **Origin & Version Validation**: `is_trusted_release_url()` restricts URLs strictly to `https://github.com/KUnKUN55/airscreen/releases/`; `is_valid_version_string()` allows only digits and dots; `version_newer()` blocks downgrade attacks.
- **Cryptographic Integrity & Authenticode Inspection**: Every downloaded installer is saved to user-isolated `%LOCALAPPDATA%\AirScreen\Updates` as `.part`, strictly verified against the release's 64-hex `SHA256SUMS.txt` (`parse_sha256_entry`), and inspected with Windows `WinVerifyTrust` (`verify_authenticode_signature`). Mismatched downloads are immediately deleted and never executed.
- **Honest Limitation**: Until an official EV/OV code-signing certificate is configured in GitHub Actions, integrity relies on GitHub TLS + `SHA256SUMS.txt`; `WinVerifyTrust` honestly logs unsigned vs signed state.

## 5. Privacy Center & Zero Telemetry

- AirScreen collects **zero analytics or telemetry**.
- The built-in **Privacy** dashboard tab shows live, real-time status of active AirPlay connections, open TCP/UDP ports, screen capture, microphone, desktop audio loopback, recording, and streaming, with a single-click **Stop All Captures Now** kill switch.
