# Release package: dist\VeloraLumina-<version>-x64.zip with the app, the default config and docs.
# The exe uses the static CRT, so no redistributable is needed. Build first: scripts\build.ps1
param([string]$Build = "$PSScriptRoot\..\build\Release", [string]$Out = "$PSScriptRoot\..\dist")
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path (Resolve-Path $Build) 'VeloraLumina.exe'
$version = (Get-Item $exe).VersionInfo.FileVersion
if (-not $version) { throw 'VeloraLumina.exe has no version resource' }
$name = "VeloraLumina-$version-x64"
$stage = Join-Path $Out $name
Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item $exe $stage
Copy-Item (Join-Path $root 'resources\config.default.json') $stage
Copy-Item (Join-Path $root 'README.md') $stage
Copy-Item (Join-Path $root 'LICENSE') $stage
@"
VeloraLumina $version

Run VeloraLumina.exe. It is not signed: if Windows shows "Windows protected your PC", click
More info, then Run anyway. It stays in the background with an icon in the notification area
(click: open the overview; right-click: Start with Windows, Quit).
  Win+Tab          open / close the overview
  VeloraLumina.exe --autostart on|off   start with Windows (per-user Run entry)
  VeloraLumina.exe --quit          stop it
  VeloraLumina.exe --no-takeover   run without taking over Win+Tab

Settings: copy config.default.json to %LOCALAPPDATA%\MissionControl\config.json and edit it.
"integration": { "takeoverWinTab": false } gives Win+Tab back to Windows Task View.
"integration": { "winKeyAlone": true } makes a tap of the Win key alone open the overview
(instead of Start; Start still opens by click or Ctrl+Esc).
"integration": { "capsLockOverview": true } makes CapsLock open the overview (Shift+CapsLock still
switches capitals).
"integration": { "search": true } makes Win+S open the search panel instead of Windows Search
(files need Everything from voidtools.com, installed and running);
"searchWithWinKey": true opens it with a tap of the Win key alone as well.
Type "open prev" in it to reopen the apps that were open when Windows was last shut down.
"integration": { "appSwitcher": true } makes Alt+Tab switch between apps: one icon per app, Down for its windows.
"integration": { "touchpadGestures": true } makes three fingers on a touchpad swipe the overview open
and closed, and a tap open the search panel; four fingers swipe between desktops (set the gestures with
three and four fingers to "Nothing" in Windows).
Nothing in Windows settings or the registry is changed; quitting the app restores everything.
Log and crash dumps: %LOCALAPPDATA%\MissionControl\
"@ | Set-Content -Encoding utf8 (Join-Path $stage 'QUICKSTART.txt')
$zip = Join-Path $Out "$name.zip"
Remove-Item -Force $zip -ErrorAction SilentlyContinue
Compress-Archive -Path "$stage\*" -DestinationPath $zip
Get-Item $zip | Select-Object Name, @{n = 'MB'; e = { [math]::Round($_.Length / 1MB, 2) } }
