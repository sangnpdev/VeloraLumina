# Agent guide

Read `docs/architecture/system-design.md` and `docs/decisions/` before changing structure.

## Rules that are easy to break

- **Thread ownership.** Every `HTHUMBNAIL`, the D3D11 device and the DComp device live on the
  compositor thread (`src/rendering/compositor_thread.cpp`). The UI thread only sends commands.
  Do not call DWM thumbnail or DComp APIs from the UI thread. The one exception is the Alt+Tab panel (`src/app/app_switcher.cpp`,
  ADR-024): plain thumbnails in a window of its own, never on screen together with the overview.
- **Hot corners** (`src/app/hot_corners.cpp`) keep one global foreground hook and a one-shot 700 ms timer, only while a corner is on: a topmost
  window of another program (the bar of MyDockFinder) can come to lie over the 2x2 px window. No mouse hook, no global reorder hook.
- **No idle work.** The compositor thread blocks on an event while idle. Do not add timers,
  polling or a capture loop. Window changes come from `SetWinEventHook`, only while the overview
  is open. The one opt-in exception is the experimental traffic lights on app windows
  (`src/app/edge_poc.cpp`, off by default, ADR-008): while enabled it keeps a global show hook (filtered by `WS_CAPTION`),
  a global foreground hook and per-target-process hooks with one process wait per process; the system-wide
  `EVENT_OBJECT_REORDER` hook (about 20 events/s while idle) exists only while an overlay that could not be made an owned
  window exists (UWP frames) and only for 2.5 s after a window appears or is activated. Keep it that way. The probe sends
  `WM_NCHITTEST` with a timeout, once per window; never to excluded, elevated or own windows. The tiling menu on the green
  dot (`src/app/tiling_menu.cpp`, ADR-009) adds only one-shot timers (hover 350 ms, close grace 200 ms, verify 150 ms). Menu and dot
  animations are paced by `src/rendering/frame_pacer.cpp`: one frame message per compositor frame, requested only while
  something moves, from one helper thread that blocks while nothing asks. Do not go back to `SetTimer` for animation: it
  ticks at ~64 Hz out of phase with the display. It is ONE popup for the whole app, never one per window; every
  dot / menu animation goes through `animTo`, which jumps under Reduced Motion. Actions never wait for an animation.
- **One animation engine.** Animate through `mc::anim` (time-based, closed form). Do not add
  per-frame integration or a second animation system for chrome.
- **Physical pixels everywhere.** The process is Per-Monitor-V2 aware (`resources/app.manifest`).
  Do not convert to logical units in layout or thumbnail code.
- **No system changes.** No registry writes (the one exception: the per-user Run value for "Start
  with Windows", written only when the user turns it on and never touching `StartupApproved`), no
  policy changes, no Explorer patching. Win+Tab
  takeover is a low-level keyboard hook owned by the process (ADR-005); it must stay removable by
  config (`integration.takeoverWinTab`) and `--no-takeover`.
- **Keyboard hook callback** (`src/input/keyboard_hook.cpp`) must stay trivial: no I/O, no locks, no
  logging inside `proc`. Windows silently drops a hook that exceeds `LowLevelHooksTimeout`.
- **Never inject a key-down without its key-up in the same `SendInput`.** `GetAsyncKeyState` also reports keys of our own chords that are
  still on their way up, so "put it back as it was" leaves the key stuck (Alt did, until 0.11.1).
- **Detector ignores synthetic input** by default; keep it that way or injected bridge keys loop.
- **Desktop tests change the user's session.** `desktop_tests.exe` and `scripts/desktop-smoke.ps1`
  create one desktop and remove only that one after checking its id. Never remove a desktop you did
  not create; never inject Ctrl+Win+F4 without that check.
- **Never inject keys into the overlay from a script**: if the overlay is not foreground, the keys
  land in the user's app. Use `VeloraLumina.exe --desktop ...` instead.
- **Undocumented APIs** only behind a provider with a Windows build allow-list and a fallback.
  No byte-pattern scanning or hard-coded offsets. The one use of the shell's internal COM is `src/desktop/window_mover.cpp`
  (ADR-010): keep its canary and confirmation, call it from a worker thread only, never call the internal switch functions.
  The one undocumented `dwmapi` export is in `src/preview/thumbnail.cpp` (ADR-011): keep plain DWM thumbnails working as the fallback.
- **Draw nothing while cards move.** Text, rings and surfaces are rasterized before the clock starts or at rest (ADR-012); one
  label cost up to 28 ms. Keep MMCSS on the compositor thread.
- **Start the animation clock after the preparation** (thumbnails created, first commit taken in by DWM). Our loop rate does
  not show dropped frames; check `presented_pct` in the benchmark.
- **Keep previews between opens, and never fade a whole layer** (ADR-013). Creating a thumbnail visual costs DWM frames, and so does
  opacity on a visual with large children: set it on the pictures.
- **Send `WM_CLOSE` only after the card has faded** (ADR-014): a destroyed window has no picture, and its card would flash.
- **Switch desktops from the overview with `VirtualDesktopProvider::jump`** (ADR-019). The Ctrl+Win+Arrow shortcut makes the shell
  slide the whole screen, our topmost overlay included; do not add a slide of ours on top of it.
- **Around a desktop switch Explorer is busy for up to a second**: do not call it from the UI thread then (`IDesktopWallpaper`), and
  start a jump only when the overlay's first picture is on screen (ADR-020).
- **Search panel** (`src/app/search_panel.cpp`, `src/search/`, ADR-021): Everything, the shell and the network are asked from the engine's own
  threads, never from the UI thread. Only a weather question may reach the network. Remember what was opened, never what was typed.
- **Last session** (`src/session/`, ADR-022): written only when Windows ends the session, on the UI thread, while Windows waits: keep `capture` well under
  a second. No timer that saves. No window title and no command line of a process goes into the file.
- **Touchpad** (`src/input/touchpad.cpp`, ADR-023): Raw Input only, registered only while the option is on. Never write Windows' own gesture settings.
- **Alt+Tab** (`src/app/app_switcher.cpp`, ADR-024): the hook only posts. A key it swallowed while switching stays swallowed until its key-up;
  Alt's key-up goes out after our chord in the same `SendInput`. The 200 ms timer runs only while switching.
  While it is on it keeps a global foreground hook, to take over from Windows' switcher in front of an elevated window.
- **Never bring a window to the front while one of our chords is on its way** (`KeyboardHook::Quiet`): an elevated window in front makes Windows
  drop the rest of the chord, and Ctrl and Alt stay down. Swallow a key-up only if Windows did not see its key-down.
- Retarget animations with `AnimatedValue::springTo` / `VisualMotion::springTo` from the current
  state. Never restart a card from a stored start rect: that drops velocity and causes a jolt.
- Integration tests must pump messages while waiting (`pump()`), and must wait for the product's
  own filter to accept new windows: the shell cloaks and re-cloaks new windows for a while.
- Pure modules (`animation`, `ui/layout`, `ui/tile_menu_layout`, `window/layout_engine`, `window/window_filter`, `ui/search_layout`, `ui/switcher_layout`, `search/search_core`, `session/session_core`, `input/touchpad_gesture`, `config`) must stay free of
  `<windows.h>` and must have unit tests in `tests/unit_tests.cpp`.

## Velora Effects development

`docs/docs-effects/` is the authoritative specification for Velora Effects (45 effect ideas: 41 planned, 4 POC-only `E38`–`E41`, plus Dynamic Effects and Effect Studio). Before any Effects design or code change, read `docs/docs-effects/README.md`, `00-PRODUCT-VISION.md`, `01-MANDATORY-RULES.md`, `02-ARCHITECTURE-AUDIT.md`, `19-MISSION-CONTROL-INTEGRATION.md`, `20-SECURITY-AND-PRIVACY.md`, `21-PERFORMANCE-STANDARDS.md`, `22-TESTING-STRATEGY.md`, `23-ACCEPTANCE-CRITERIA.md`, and `24-IMPLEMENTATION-ROADMAP.md`, plus the relevant technical/effect specifications and Phase 01 audit deliverables (`docs/architecture/velora-effects-architecture-audit.md`, `docs/architecture/velora-effects-integration-proposal.md`, `docs/technical-research/velora-effects-feasibility.md`, `docs/benchmarks/velora-effects-performance-baseline.md`).

- **Preserve existing Mission Control.** Follow binding rules `M-01`–`M-20` alongside all rules above. Preserve existing Mission Control behavior, UI, C++20/Win32/D3D11/D2D1/DirectComposition stack, design language, gestures, shortcuts, animations, and measured performance. Do not replace the language/framework (do not introduce Rust or Electron/WebView) or perform unrelated refactors.
- **Phase-by-phase execution only.** Work strictly within the currently approved roadmap phase (`24-IMPLEMENTATION-ROADMAP.md`). Do not implement unapproved phases or bulk-implement the catalog. `E02` Golden Mai is `P0` and must have distinct assets and material profiles from `E03` Peach Blossom and `E04` Sakura. `E38`–`E41` are POC-only research items until separately approved.
- **Native, safe, bounded, opt-in.** Reuse verified existing services where compatible; keep effects off by default (feature-flagged, zero idle simulation/rendering when disabled), click-through, non-activating, bounded in CPU/RAM/GPU/queues, and suppressed cleanly across Mission Control transitions. Never use DLL injection, DWM/Explorer patching, privilege escalation, application content capture/OCR, input history recording, executable preset scripts, arbitrary user shaders, or undisclosed network traffic.
- **Evidence-based reporting and gates.** Audit actual source before editing; never invent file paths, APIs, findings, test results, or performance numbers. Every phase requires functional, regression, security/privacy, and paired performance validation against the measured baseline. Report explicit statuses (`VERIFIED`, `PROPOSED`, `UNVERIFIED`, `PASS`, `FAIL`, `BLOCKED`, `NOT TESTED`) with commands and evidence; never claim completion while mandatory gates are failing or untested. If a supported Windows API cannot satisfy a requirement, stop at the gate, document the limitation, and request a scoped decision.

## Verify before claiming done

```powershell
scripts\build.ps1                                                   # build + unit tests
build\Release\integration_tests.exe build\Release\mc_testwin.exe    # real DWM
benchmarks\run-phase1.ps1                                           # performance claims need numbers
```

Never report performance numbers that were not measured by `benchmarks/`.
