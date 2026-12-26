# ADR-024: An app switcher on Alt+Tab

- Status: Accepted, opt-in (`AppSwitcher`, `ui/switcher_layout`, `integration.appSwitcher`, off by default)
- Date: 2026-12-26
- Extends: ADR-005 (keyboard hook, bridge chords), ADR-021 (glass panel)

## Context

Windows' Alt+Tab shows every window, so three windows of one editor push the browser away. On a Mac one icon stands for one app,
and the windows of the chosen app are a second step. Windows has no setting for that.

## Decision

1. **The hook takes Alt+Tab, and every other key while Alt stays down after it.** It only posts a message; the panel never has the
   focus. Ctrl+Alt+Tab and Win+Alt+Tab stay with Windows.
2. **Letting go of Alt sends our own chord** (Ctrl+Alt+F19), then the Alt key-up, in one `SendInput`. The chord gives us the right
   to bring a window to the front, and the app below does not take Alt for a lone tap and open its menu.
3. **An eaten key stays eaten until it goes up**, also when Alt went up first. Otherwise its repeats would be typed into the next app.
4. **A quick Alt+Tab shows nothing.** The panel comes after 90 ms, or with the second key.
5. **One app is one AppUserModelID**, or one exe when there is none; a UWP window counts as the app inside its frame. The app in front
   comes first, the others in z-order, which is the order of last use. Only windows of this desktop, as Windows does by default.
6. **The second row holds plain DWM thumbnails, made on the UI thread.** This is the one exception to the rule that thumbnails belong
   to the compositor thread: that thread draws the overview's window, and these are few, short-lived and in a window of their own. The
   switcher is never on screen together with the overview.
7. **Names and icons come from a short-lived thread** and are kept; the shell can take long for the first ones.
8. **A 200 ms timer runs only while switching.** Nobody tells us when Alt goes up in front of an elevated window, or when a window closes.

9. **Nothing comes to the front while a chord is on its way** (`KeyboardHook::Quiet`). `WM_HOTKEY` arrives 2 to 9 ms before the
   key-ups of its chord. When we brought an elevated window to the front in that time, Windows dropped those key-ups, and Ctrl and
   Alt stayed down for every app until the next lock screen.
10. **A key-up is swallowed only if Windows did not see the key go down.** Windows' switcher had seen Tab, we took its key-up, and
    Tab stayed down.
11. **A minimized elevated window is restored with `WM_SYSCOMMAND`.** Windows refuses `ShowWindow` on it but does give it the focus,
    so all typing went into a window that nobody saw.
12. **With an elevated window in front, our panel takes over from Windows' switcher.** The hook is blind there, so Explorer starts its
    own. Its window (`ForegroundStaging`, then `XamlExplorerHostIslandWindow`) comes to the front about 50 ms before it is drawn; we
    see that through a foreground hook, which exists only while the option is on, and take the focus. From then on the keys reach us.
    Only this way does the panel have the focus. If Microsoft renames these classes, Windows' switcher stays, as it was before.

## Consequences

- `W` and `Q` send `WM_CLOSE`: an app that asks about unsaved work does so, and stays until it is answered.
- When a chosen app has more windows than fit in one row (about 12 or more), the last ones have no picture; the arrow keys still reach them.
