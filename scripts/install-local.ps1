$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$stage = Join-Path $root "out\install-stage"
$dest = "C:\Program Files\AirScreen"

if (-not (Test-Path (Join-Path $stage "AirScreen.exe"))) {
    throw "Staged AirScreen.exe not found at $stage"
}

Get-Process -Name AirScreen -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

New-Item -ItemType Directory -Force -Path $dest | Out-Null
Copy-Item -Force -Path (Join-Path $stage "*") -Destination $dest

# Refresh Windows Firewall rule scoped to Private and Domain profiles
& netsh advfirewall firewall delete rule name="AirScreen" | Out-Null
& netsh advfirewall firewall add rule name="AirScreen" dir=in action=allow program="$dest\AirScreen.exe" enable=yes profile=private,domain | Out-Null

# Ensure Desktop and Start Menu shortcuts exist
$wsh = New-Object -ComObject WScript.Shell
$desktopLink = Join-Path ([Environment]::GetFolderPath("CommonDesktopDirectory")) "AirScreen.lnk"
$sc = $wsh.CreateShortcut($desktopLink)
$sc.TargetPath = "$dest\AirScreen.exe"
$sc.WorkingDirectory = $dest
$sc.Save()

$startDir = Join-Path ([Environment]::GetFolderPath("CommonPrograms")) "AirScreen"
New-Item -ItemType Directory -Force -Path $startDir | Out-Null
$startLink = Join-Path $startDir "AirScreen.lnk"
$sc2 = $wsh.CreateShortcut($startLink)
$sc2.TargetPath = "$dest\AirScreen.exe"
$sc2.WorkingDirectory = $dest
$sc2.Save()
