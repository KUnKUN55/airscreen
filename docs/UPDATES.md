# KunkunIce AirScreen — Update & Migration System

## 1. Channels & Policies

AirScreen v2.0.0 replaces the v1.4.1 force-quit updater with user-controlled update policies and channels (configured in **Settings → Updates**):

- **Channels**:
  - `Stable` (`/repos/KUnKUN55/airscreen/releases/latest`)
  - `Preview` (`/repos/KUnKUN55/airscreen/releases?per_page=1`)
- **Policies**:
  - `Auto` — Prompts and downloads when idle (never interrupts live mirroring, recording, or streaming).
  - `Ask First` (default) — Shows an update badge and prompts only when idle; deferring never closes AirScreen.
  - `Notify Only` — Shows a non-intrusive tray notification and dashboard badge without modal interruption.
  - `Manual` — Disables background checks; user clicks **Check for Updates** manually.

## 2. Verified Download & Install Flow

1. `check_for_update_async()` fetches release metadata (`tag_name`, `html_url`, `body` release notes) over HTTPS.
2. Validates `is_valid_version_string(v)`, `is_trusted_release_url(url)`, and `version_newer(v, AIRSCREEN_VERSION)` (downgrade protection).
3. `download_update_async()` downloads `SHA256SUMS.txt`, extracts the exact 64-hex digest via `parse_sha256_entry()`, downloads `AirScreen-Setup-<v>.exe.part` into `%LOCALAPPDATA%\AirScreen\Updates`, computes SHA-256 via Windows CNG (`BCrypt`), rejects & deletes on mismatch, verifies Authenticode state via `WinVerifyTrust`, and launches the verified installer silently (`/SILENT /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS`).

## 3. Safe Configuration & Profile Migration

- `settings.ini` carries `SchemaVersion=2`.
- When loading a v1.4.x `settings.ini` (`SchemaVersion < 2`):
  - A one-time pre-migration backup `settings.ini.v1.bak` is created automatically.
  - Legacy `DarkMode=1` cleanly maps to `ThemeMode=1` (Dark).
  - Legacy `Transition=1` (Cut) cleanly maps to `TransitionKind=0` (Cut).
  - All existing v1.4.x settings, hotkeys, recording folders, and `.scenes` profiles remain 100% compatible and untouched.
- If a primary `settings.ini` is ever missing or truncated by a power cut, `load_settings()` automatically falls back to `settings.ini.bak`.
