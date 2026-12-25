# ADR-020: Ctrl+Win+Left/Right slide the windows themselves

- Status: Accepted, opt-in (`App::slideDesktop`, `integration.slideDesktopKeys`, off by default)
- Date: 2026-12-24
- Extends: ADR-005 (keys the hook takes), ADR-019 (the jump and the slide)

## Context

ADR-019 made a desktop switch from the overview one slide that starts at once. Outside the overview, Ctrl+Win+Left/Right
still ran Windows' own animation, which only starts once the shell has done the switch.

## Decision

1. **The keyboard hook takes the arrow** while the option is on, and in the open overview always. It injects a bridge chord of
   ours, Ctrl+Alt+F21 (left) or F22 (right), as it does for Win+Tab. A posted message would be simpler, but only a hotkey gives
   the process the right to the foreground, and the jump of ADR-019 needs that.
2. **The overlay comes up without an overview.** The cards of the current desktop lie exactly on their windows and the bare
   wallpaper is behind them, so the first frame looks like the desktop. From there it is a click on a tile (ADR-019): the
   windows of both desktops slide as one picture, land on their real places, and the overlay goes.
3. **The taskbar stays.** The overlay is transparent outside the work area, so the real taskbar is seen all the time.
4. **Another press on the way** goes on from the current position and velocity.
5. **The jump waits for the first picture** (`kMsgEnterDone`). Started at once, it could win the race on a busy computer: the
   first frame then took 180 ms, and the other desktop flashed up before the slide.
6. **Explorer is not asked for the wallpapers near a switch.** It is busy for up to a second then. The question held up the UI
   thread, which took a finished jump for a lost one and gave up on jumps. It is asked 3 s after the slide, and the timeout
   reads the current desktop before it calls a switch lost.
7. **Windows' own switch is the fallback**: with animations off in Windows, without thumbnail visuals (ADR-011), or once a jump
   was not reported, the app sends the shortcut on.

## Evidence

Scratch measurement with desktop duplication on one computer (build 26200, two monitors, 3 desktops), not from `benchmarks/`.
The key press was simulated: ours as the hotkey message, Windows' as the injected shortcut.

| From the press | Ours (4 switches) | Windows (2 switches) |
|---|---|---|
| first motion | 79-115 ms | 336-397 ms |
| last motion | 818-862 ms | 654-717 ms |

The slide starts about 250 ms sooner and ends about 150 ms later, since it runs longer. Two presses 150 ms apart made one
movement to the right desktop in both directions. A desktop without windows stays current. In 8 captured slides the other
desktop did not show early; before decision 5 it did in 1 of 2.

## Known limits

- Needs `integration.takeoverWinTab`, because it is the same hook.
- Not taken, so still Windows' animation: Windows' own four-finger touchpad swipe (ours: ADR-023), Ctrl+Win+D and Ctrl+Win+F4, and any key while an
  elevated window is in the foreground.
- Desktop icons and windows that never have a card are hidden behind the bare wallpaper during the slide.
- With the Focus Dimmer on, the windows being left turn dark at once as they start to slide, not gradually.
- The mouse does not reach the windows until the overlay is gone. The keyboard does as soon as the switch is reported.
