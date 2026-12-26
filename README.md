<p align="center">
  <img src="resources/app-icon.png" width="112" alt="VeloraLumina icon">
</p>

<h1 align="center">VeloraLumina</h1>

<p align="center">
  A native Windows 11 desktop experience: a Mission Control-style overview of every open window,<br>
  virtual desktops, window tiling and opt-in GPU desktop effects.<br>
  C++20 · Win32 · DWM thumbnails · DirectComposition. No Electron, no WebView, no Explorer patching.
</p>

<p align="center">
  <a href="https://github.com/sangnpdev/VeloraLumina/releases/latest"><img alt="Release" src="https://img.shields.io/github/v/release/sangnpdev/VeloraLumina?label=release"></a>
  <a href="https://github.com/sangnpdev/VeloraLumina/actions/workflows/build.yml"><img alt="Build" src="https://github.com/sangnpdev/VeloraLumina/actions/workflows/build.yml/badge.svg"></a>
  <img alt="Platform" src="https://img.shields.io/badge/Windows%2011-x64-0078D4">
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-green"></a>
</p>

---

**Status: 0.12.0.** Phases 0–6 done. What works, what was measured and the known issues:
[`docs/benchmarks/phase-1.md`](docs/benchmarks/phase-1.md) … [`phase-6.md`](docs/benchmarks/phase-6.md).

Settings stay in `%LOCALAPPDATA%\MissionControl\`, so existing configs keep working. Upgrading from a version before
0.9.2: the app is now `VeloraLumina.exe`; if Start with Windows was on, untick and tick it again so it points to the new exe.

## Highlights

- **Overview on Win+Tab + Type-to-Filter.** All windows spread out with spring animations; windows of the same app sit together (ADR-015). Start typing while open to filter matching windows immediately with a live Spotlight-style search pill.
- **Search on Win+S (opt-in).** A Spotlight-style panel: apps, files on every drive while you type, sums (`248 * 4`) and the weather (`weather in Tokyo`), with a preview of the chosen file. Files come from [Everything](https://www.voidtools.com/), which you install yourself (ADR-021).
- **`open prev`: the last session back.** Type it in the search panel after a restart: the apps that were open at shutdown start one after the other, light ones first, and their windows go back to their places (ADR-022).
- **Touchpad gestures (opt-in).** Three fingers: swipe up and the overview follows them, swipe down closes it, a tap opens the search panel. Four fingers: swipe left or right to slide to the next desktop (ADR-023).
- **App switcher on Alt+Tab (opt-in).** One icon per app, last used first; `↓` shows live pictures of the chosen app's windows to pick from. A quick tap goes back to the previous app at once (ADR-024).
- **Virtual desktops.** A desktop strip on top: switch, create, and drag windows between desktops (ADR-003, ADR-010).
- **Hot Corners (zero idle CPU).** Optionally trigger Mission Control, App Exposé, or Show Desktop by moving the cursor into any screen corner.
- **Focus Dimmer (opt-in, HazeOver-style).** Subtly dims everything behind your active foreground window (0% CPU between window switches; auto-hides in fullscreen and Mission Control).
- **Smooth previews.** On build 26200, previews are composition visuals and are kept between opens (ADR-011, ADR-013).
- **Gestures.** Scroll or swipe to scrub the overview closed; three-finger swipes map to the hotkeys.
- **Quick Look and App Exposé.** `Space` enlarges a window; one chord shows only the foreground app's windows.
- **Traffic lights & Window Tiling (opt-in).** macOS-style buttons on app windows with a 9-layout hover tiling menu (ADR-008, ADR-009), plus optional `Ctrl+Alt+Win+Arrows / C / T / M` shortcuts (tile halves & quarters, Center window, Pin Always-on-Top with subtle accent border, and Move to Next Monitor).
- **Same-App Window Cycling & Middle-Click Close.** Optional `Alt+\`` / `Alt+Shift+\`` (macOS `Cmd+\`` style) cycles only windows of the active app in stable order; middle-click any card in Mission Control to close it cleanly.
- **Velora Effects (opt-in).** 45 GPU desktop effects in click-through overlays, browsable with animated vector preview cards, zero idle cost when off.
- **Native Control Center & Quick Tray Flyout.** One Direct2D + Windows 11 Mica UI (English & Vietnamese) with interactive hotkey recording, 1-click JSON setup Export/Import, and manual GitHub update checking — releases all UI/GPU memory as soon as you close it.
- **Leaves your system alone.** No Windows setting, policy or shortcut is changed. Quit the app and everything is back.

## Download

If you find VeloraLumina useful, please **star this repository on GitHub**!

1. Get `VeloraLumina-<version>-x64.zip` from [GitHub Releases](https://github.com/sangnpdev/VeloraLumina/releases/latest).
2. Extract it anywhere and run `VeloraLumina.exe`. Nothing to install; Windows 11 x64. On first run, the Control Center opens once to show shortcuts and quick toggles.
3. The exe is not signed. If SmartScreen warns, click **More info**, then **Run anyway**.

Moving windows between desktops and the smoothest previews need Windows build 26200. On other builds those parts fall
back or stay off (ADR-010, ADR-011).

## Keys and gestures

| Action | Input |
|---|---|
| Open / close the overview | `Win+Tab` (an extra hotkey can be set in Control Center) |
| Search *(opt-in)* | `Win+S`; `↑` `↓` choose, `Enter` opens, `Ctrl+Shift+Enter` runs a program as administrator (Windows asks first), `Ctrl+Enter` shows the folder (in [Arke](https://github.com/Koimsurai/Arke) if it is installed, else in File Explorer), `Ctrl+C` copies the path, `Esc` closes |
| Reopen the apps of the last session | Type `open prev` in the search panel, `Enter`; again to stop |
| Switch apps *(opt-in)* | Hold `Alt`, `Tab` / `Shift+Tab`; `↓` then `←` `→` choose a window, `W` closes it, `Q` closes the app, `Esc` cancels |
| Three fingers on a touchpad *(opt-in)* | Swipe up opens the overview, swipe down closes it, a tap opens the search panel |
| Four fingers on a touchpad *(opt-in)* | Swipe left or right to go to the next or previous desktop |
| Filter windows while open | Start typing any letters (`Backspace` / `Esc` to clear, `Enter` to focus) |
| Switch to a window | Click it, or arrow keys + `Enter` |
| Leave the overview | `Esc`, click the background, or scroll down |
| Quick Look | `Space` (again, `Esc` or a click outside to put it back) |
| Rearrange windows | Drag a window over the others (`Esc` undoes) |
| Move a window to a desktop | Drag it onto a desktop tile, or onto `+` for a new one |
| Go to a desktop | Click its tile (`Alt`+click stays in the overview) |
| Switch desktop and stay | Scroll sideways, `Ctrl+←` / `Ctrl+→` (with or without `Win`), or `1`–`9` |
| New desktop | `Ctrl+N` or the `+` tile |
| App Exposé | `Ctrl+Shift+Alt+Down` (customizable in Control Center) |
| Cycle windows of same app *(opt-in)* | `Alt+\`` / `Alt+Shift+\`` (macOS `Cmd+\`` style, stable order) |
| Close card in overview | Middle-click any window card (or click its red dot / close button) |
| Window Shortcuts *(opt-in)* | `Ctrl+Alt+Win+←/→/↑/↓` (tile), `C` (Center), `T` (Pin Always-on-Top), `M` (Next Monitor) |

The app lives in the notification area. Left-click the icon to toggle Mission Control. Right-click opens a native **Quick Tray Flyout** (Acrylic/Mica) with instant switches for **Traffic Lights**, **Velora Effects**, **Focus Dimmer**, **Control Center**, and **Quit**.

**Control Center** is one native window (Direct2D + Windows 11 Mica, **English / Tiếng Việt**) for every setting: Home, Mission Control (including Hotkey Recorder & Hot Corners), Traffic Lights & Tiling, Velora Effects (45 visual preview cards with hover-to-animate), and System & About. Changes apply at once, auto-save to `config.json`, and all UI/GPU memory is released on close.

With Windows "Animation effects" off (Settings › Accessibility › Visual effects), the overview fades instead of moving
windows.

## Command line

```powershell
VeloraLumina.exe                          # resident; Win+Tab toggles the overview
VeloraLumina.exe --show                   # also opens the overview immediately
VeloraLumina.exe --no-takeover            # leave Win+Tab to Windows Task View
VeloraLumina.exe --quit                   # stop the running instance (Win+Tab goes back to Task View)
VeloraLumina.exe --autostart on|off       # Start with Windows
VeloraLumina.exe --desktop next|prev|new|N  # send a desktop command to the running instance
VeloraLumina.exe --search                 # open or close the search panel (needs integration.search)
VeloraLumina.exe --control-center         # open Control Center
VeloraLumina.exe --effects-settings       # open Control Center on the Velora Effects page
```

Launching the exe again while it runs toggles the overview.

## Configuration

Copy [`resources/config.default.json`](resources/config.default.json) to `%LOCALAPPDATA%\MissionControl\config.json`
and edit it. Restart the app to apply. Any error rejects the whole file; the log lists each error with its key path.
The file holds springs, easings, durations, stagger, dim, hover, desktop transition, gesture and blur.

Useful `integration` keys:

| Key | Default | Effect |
|---|---|---|
| `takeoverWinTab` | `true` | `false` gives Win+Tab back to Windows Task View |
| `winKeyAlone` | `false` | `true`: a tap of Win alone opens the overview. Start still opens by click or `Ctrl+Esc` |
| `slideDesktopKeys` | `false` | `true`: `Ctrl+Win+←` / `→` slide the windows at once instead of Windows' own animation (needs `takeoverWinTab`) |
| `search` | `false` | `true`: `Win+S` opens the search panel instead of Windows Search (needs `takeoverWinTab`; files need Everything) |
| `searchWithWinKey` | `false` | `true`: a tap of Win alone opens the search panel too (needs `search`; goes before `winKeyAlone`). Start still opens by click or `Ctrl+Esc` |
| `capsLockOverview` | `false` | `true`: `CapsLock` opens the overview; `Shift+CapsLock` still switches capitals (needs `takeoverWinTab`) |
| `appSwitcher` | `false` | `true`: `Alt+Tab` switches between apps instead of windows; while dragging a file, rest on an app to bring it to the front and drop there (needs `takeoverWinTab`) |
| `touchpadGestures` | `false` | `true`: gestures with three and four fingers on a precision touchpad (needs `takeoverWinTab`, and "Nothing" for three-finger swipes and taps and four-finger swipes in Settings › Bluetooth & devices › Touchpad) |
| `hotkey` | `""` (off) | Optional always-on hotkey: Ctrl, Alt, Shift, Win + A–Z, 0–9, F1–F24, Space or an arrow; or `Pause` alone |
| `appExposeHotkey` | `Ctrl+Shift+Alt+Down` | App Exposé chord; press it again to close |
| `moveBetweenDesktops` | `true` | Drag windows between desktops (build 26200 only) |
| `compositionThumbnails` | `true` | `false` uses plain DWM thumbnails everywhere |

**Touchpad gestures.** The hotkeys are `RegisterHotKey` chords, so they also answer synthetic keys. In Settings ›
Bluetooth & devices › Touchpad › Advanced gestures, set the three-finger swipe up to `hotkey` and the swipe down to
`appExposeHotkey`. That gives the macOS gestures. (The Win+Tab hook ignores synthetic Win+Tab.)

## Velora Effects

Opt-in native GPU desktop effects: per-monitor `D3D11 + Direct2D 1.1 + DirectComposition` overlays. They are
click-through and never take focus. They are off by default and cost nothing while off.

- Turn them on from the tray menu, or open the Velora Effects page in Control Center (`--effects-settings`).
- Settings and user presets are saved atomically in `%LOCALAPPDATA%\MissionControl\effects.json`.
- Effects pause on their own during Mission Control transitions, session lock, fullscreen apps and battery saver.

Specification: [`docs/docs-effects/`](docs/docs-effects/README.md).

## Privacy and system changes

- **No system changes.** No Windows setting, policy, shortcut or Explorer file is changed.
- **Win+Tab takeover** is a low-level keyboard hook owned by the app (ADR-005). If the app quits or crashes, Win+Tab
  opens Task View again. The taskbar Task View button always opens Windows Task View.
- **One registry value, only on request.** Start with Windows writes
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\MissionControl` when you tick it and removes it when you untick it.
  It also shows in Settings › Apps › Startup.
- **Network.** The app makes no network requests by default. Two features ask `api.open-meteo.com` (and
  `geocoding-api.open-meteo.com` for the name of a place) for the current weather: the weather-driven dynamic effect,
  when you turn it on and give a city or coordinates, and the search panel, when you type a weather question. Nothing
  else you type there leaves the computer.
- **Search history.** The panel remembers which apps and files you opened from it (not what you typed) in
  `%LOCALAPPDATA%\MissionControl\search-history.txt`. Its "…" menu clears it.
- **Last session.** While `search` is on, a shutdown or sign-out writes which apps were open and where their windows were to
  `%LOCALAPPDATA%\MissionControl\session.json`, over the file of the one before. Window titles are kept only as hashes; the folders open in File Explorer are kept.
- **Files.** Log: `%LOCALAPPDATA%\MissionControl\mc.log`, rewritten on every start. Crash dumps go to the same folder.

## Build from source

Requirements: Visual Studio 2022 or later with the C++ x64 toolset and Windows SDK 10.0.22000+ (developed with VS 2026,
MSVC 14.50, SDK 10.0.26100). CMake and Ninja come with Visual Studio.

```powershell
scripts\build.ps1                 # Release build + unit tests
scripts\build.ps1 -Config Debug
scripts\package.ps1               # dist\VeloraLumina-<version>-x64.zip
```

Output in `build\Release\`: `VeloraLumina.exe`, `mc_testwin.exe`, `unit_tests.exe`, `integration_tests.exe`.

App icon: `resources\app-icon.png` → `scripts\make-icon.ps1` → `resources\app.ico` (16–256 px).

### Animation demo

```powershell
build\Release\mc_animdemo.exe                                     # uses %LOCALAPPDATA%\MissionControl\config.json if present
build\Release\mc_animdemo.exe --config resources\config.default.json
```

One panel per primitive: easing, springs, stagger, scale/hover, translation with interruption, opacity/dim, desktop
switch with parallax, gesture (drag it), shared transition. `R` reloads the config while it runs; `Esc` quits.

## Test

```powershell
build\Release\unit_tests.exe
build\Release\integration_tests.exe build\Release\mc_testwin.exe   # needs a desktop session; opens test windows
build\Release\desktop_tests.exe        # CHANGES the session briefly: creates, switches, removes one desktop
scripts\desktop-smoke.ps1              # same, driving the running overview; restores the start state
scripts\ui-smoke.ps1                   # keyboard focus and scroll gesture via messages posted to the overlay only
scripts\takeover-smoke.ps1             # INJECTS Win+Tab: takeover works, and Task View returns after killing the app
scripts\stress.ps1                     # 200 rapid toggles, simulated display change/resume, 30 desktop switches
```

## Benchmark

```powershell
benchmarks\run-phase1.ps1                                  # idle 300 s + 5/10/20/30 windows x 10 cycles
benchmarks\run-phase1.ps1 -SoakCycles 200 -IdleSeconds 0   # add a soak with window churn
```

Results go to `benchmarks\results\` (`summary.csv`, per-frame `frames_*.csv`, per-sample `samples_*.csv`). The overlay
takes over the screen while the benchmark runs.

## Project layout

| Path | Content |
|---|---|
| `src/animation` | Pure animation engine: Bézier, analytic spring, curves, stagger |
| `src/ui` | Pure overview layout |
| `src/window` | Window filter (pure) and Win32 enumeration/activation |
| `src/preview` | RAII DWM thumbnail |
| `src/rendering` | DComp chrome and the compositor-clock frame thread |
| `src/effects` | Velora Effects: overlays, particles, settings and studio |
| `src/app` | Lifecycle, overlay window, input, CLI |
| `docs/` | Research, architecture, [ADRs](docs/decisions/), benchmark reports |

## Releasing

Set the version in `CMakeLists.txt`, commit, then push a tag with that version, for example
`git tag v0.9.7 && git push origin v0.9.7`. [`build.yml`](.github/workflows/build.yml) builds, runs the unit tests,
checks the tag against the version and publishes the zip as a GitHub release.

## License

MIT, see [`LICENSE`](LICENSE).
