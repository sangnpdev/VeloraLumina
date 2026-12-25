# ADR-023: Three and four fingers on a touchpad

- Status: Accepted, opt-in (`Touchpad`, `TouchpadGesture`, `integration.touchpadGestures`, off by default)
- Date: 2026-12-26
- Extends: ADR-005 (bridge chords), ADR-021 (search panel)

## Context

On a Mac the overview follows three fingers. Windows uses the same gestures for Task View and offers programs no event for them;
in its settings a gesture can only send keys, once, when it is over.

## Decision

1. **Raw Input of the touchpad** (`RegisterRawInputDevices`, usage page 0x0D, usage 0x05, `RIDEV_INPUTSINK`). It is documented,
   needs no driver and no hook, and is silent while no finger touches the pad. It only listens: Windows still gets everything.
2. **Millimetres, not pixels.** The pad reports its size, so a swipe is as long on a small pad as on a large one.
3. **The overview follows the fingers** through the mechanism that a scroll out of it already uses. 38 mm is the whole way; when
   the fingers go up, the speed decides whether it opens or closes. Up opens, down closes, a tap opens the search panel.
4. **Opening sends our own chord.** Windows lets a program come to the front only after a hotkey or a click for it; raw input
   does not count. So the option needs `takeoverWinTab`.
5. **Four fingers left or right switch the desktop**, one per swipe, after 6 mm. They send the chord of Ctrl+Win+Arrow (ADR-020),
   so it is the same slide, in the overview or not. The slide does not follow the fingers: the windows of the other desktop have
   no picture on screen before the switch has begun.
6. **Windows must leave these gestures alone** ("Nothing" for swipes and taps in Settings). We read that setting and open the page
   when it is not so. We never write it.
7. **What is not a gesture:** a fifth finger, three fingers sideways, four up or down, a finger that joins more than 0.35 s after the first, a palm.

## Consequences

- Only precision touchpads work. Pads with a driver of their own that look like a mouse report no fingers.
- Of Windows' own gestures only the four-finger tap can stay on.
