# ADR-019: A desktop switch is one slide, started at once

- Status: Accepted (`App::requestDesktop`, `VirtualDesktopProvider::jump`, `CompositorThread::slideOffset`)
- Date: 2026-12-24
- Extends: ADR-003 (how a desktop is switched), ADR-004, ADR-005 (keys the hook takes)

## Context

Switching desktops from the overview stuttered. Three causes, measured on build 26200 with desktop duplication:

1. **Nothing moved until the shell reported the switch**, 320 to 580 ms after Ctrl+Win+Arrow.
2. **A click on a tile ran two animations**: the cards slid into the overview's grid, stopped, and then flew out.
3. **The shell's own switch animation carries the whole screen, our topmost overlay included.** It starts 30 to 40 ms after
   the registry change and runs for 260 to 340 ms, on top of our slide. A topmost tool window is not exempt. Turning
   transitions off, a layered, owned, transparent or no-activate window, and `DWMWA_DISALLOW_PEEK` do not change that.
   `DWMWA_EXCLUDED_FROM_PEEK` keeps the window in place but hides it for most of the switch.

## Decision

1. **Jump instead of the shortcut.** From the overview, an invisible helper window of ours is moved to the target desktop with
   the public `IVirtualDesktopManager::MoveWindowToDesktop` and activated. The shell goes straight to that desktop, however far
   away, plays no animation, and reports it within about 60 ms. The helper is then destroyed and the overlay is the foreground
   window again.
2. **The shortcut stays as the fallback**: when the overlay cannot be the foreground window, when a call fails, and until the
   app restarts once a jump was not reported within 700 ms.
3. **Slide on request, not on report.** The windows of the target desktop are listed at once
   (`IVirtualDesktopManager::GetWindowDesktopId`), and the report only corrects the list.
4. **One value moves everything.** Cards and backdrop follow one critically damped spring counted in desktops, so a second
   switch in mid-flight goes on from the current position and velocity. Cards are cut at the edge of their monitor.
5. **A click lands.** The cards of the target desktop slide straight to the real places of their windows while the overview
   goes. Its last picture is held until the switch is reported.
6. **Ctrl+Win+Left/Right while the overview is open** are taken by the keyboard hook and use the same way. Outside the
   overview they stay Windows' own unless the user turns on ADR-020.
7. **A switch that is not ours gets no slide of ours**, as the shell already slides the whole screen, the overview with it.

## Known limits

- Creating a desktop (`+`, Ctrl+N, Ctrl+Win+D) and removing one still go through the shell's shortcut and its animation.
  No public call creates a desktop, and ADR-010 keeps the internal `CreateDesktop` out.
- Outside the overview, Windows animates its switches itself; ADR-020 is an opt-in for Ctrl+Win+Left/Right.
- Taking Ctrl+Win+Arrow needs the hook (`integration.takeoverWinTab`). Without it, Windows switches and animates.
- A key pressed in the moment the helper window is in the foreground is lost.
