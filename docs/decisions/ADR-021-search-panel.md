# ADR-021: A search panel on Win+S, with Everything as the engine for files

- Status: Accepted, opt-in (`SearchPanel`, `search::SearchEngine`, `integration.search`, off by default)
- Date: 2026-12-24
- Extends: ADR-005 (keys the hook takes)

## Context

Windows Search only covers the folders it indexes, and its panel does not fit this app. Wanted: one field in the style of
Spotlight that finds apps and files on every drive while typing, and stays light.

## Engines considered

| Engine | Every drive | While typing | Cost |
|---|---|---|---|
| Windows Search (`SystemIndex`) | only indexed folders | yes | its service must run |
| Our own reader of the NTFS tables | yes | yes | administrator rights or a service of ours, and an index to keep |
| Everything (voidtools) | yes | yes | another program, about 200 MB of memory with 3.7 million names |

Everything already solves the hard part, has a service for the rights, and documents its interface. It is not shipped with the
app: without it, apps, sums and the weather still work, and the panel says what is missing.

## Decision

1. **Win+S is taken like Win+Tab.** The hook swallows S and injects our chord, Ctrl+Alt+F20. Only without Shift, Ctrl and Alt:
   Win+Shift+S stays the screenshot. `VeloraLumina.exe --search` does the same for scripts and other launchers.
   With `integration.searchWithWinKey` (off by default) a tap of Win alone opens the panel too, the way `winKeyAlone` opens the
   overview (ADR-005, point 5); if both are on, search wins. Start still opens by click or Ctrl+Esc.
2. **Everything is asked over its window messages** (`WM_COPYDATA`), from a thread of its own. If it does not run, it is started
   with `-startup`, which shows no window. No DLL of it is loaded.
3. **Several questions, best first.** Names that begin with the text, then names that contain every word, both without folders
   full of machine-made files (Windows, AppData, ProgramData, `node_modules`, folders starting with a dot). The whole
   computer only when those found next to nothing. What was found for "rep" is sorted again for "repo" at once, so rows are
   there before the first reply. A reply to an older text is dropped.
4. **We rank.** How the name matches, then the folder, the date and what was opened before. The dates are read from the disk for
   the best 48 only; Everything's date index would cost another 80 MB.
5. **Three threads that sleep when idle**: questions and ranking, shell pictures, weather. A slow thumbnail or a slow network
   never holds up a search, and nothing of this runs on the UI thread. Files that are only in the cloud are not downloaded for
   a thumbnail.
6. **Windows.UI.Composition for this one window.** Blurred glass with corners of 24 px is not possible with the DWM backdrop
   (fixed small corners) or with DirectComposition (no blur of what is behind). Movement still comes from `mc::anim` and the
   frame pacer. The glass recolors what is behind it (more saturated, lighter, a little blue) instead of a tint on top, which made it
   gray over dark windows. With transparency effects off, on Windows 10 and with high contrast, the panel is opaque.
7. **A real edit control takes the keys**, invisible, under our own text. Input methods, the clipboard, undo and screen readers
   work as everywhere. A hidden live region tells screen readers the chosen row.
8. **The window, its device and the threads exist while the option is on**, so the panel opens at once.
9. **The weather is asked only for a weather question** ("weather in Tokyo", "thời tiết Hà Nội"), half a second after the last
   key, from Open-Meteo. Only the name of the place is sent. Enter then opens a web search for the question in the
   browser. No other text leaves the computer.
10. **What was opened is remembered** in `search-history.txt` (300 entries: how often, the last day, the path). What was typed is
    not. The "…" menu clears it.
11. **Web links do not go through the shell in our process.** For `.url` and `.website` files and for apps that are only a web
    page, the shell loads `ieframe.dll`, which creates the Favorites folder again; Controlled Folder Access then reports the app,
    once per run. We read the icon named in the file (or take the browser's), and Explorer opens the file.
12. **Run as administrator** (Ctrl+Shift+Enter, a button for apps, the "…" menu for files) uses the shell's `runas` verb, so Windows
    asks the user each time; the app itself never runs elevated. The panel stays open until Windows has its answer: the question
    comes to the front only if the window that asks is the foreground window.
13. **Folders open in Arke when it is installed**, otherwise in what Windows uses (File Explorer). Arke is found through the Start
    menu shortcut it writes at every start, looked up when a folder is opened. `arke.exe "<folder>"` opens a folder;
    `arke.exe --api` with `open` and `select` shows a file in its folder, in a new tab. If Arke does not start, File Explorer opens.

## Evidence

Scratch measurements on one computer (build 26200, 240 Hz, 3.7 million names in Everything 1.4), not from `benchmarks/`. The
text was set letter by letter with messages, no keys were injected.

| | |
|---|---|
| from the open command to a visible window | 4-19 ms (4 times) |
| UI thread per letter | 0.4-1.0 ms |
| from a letter to a changed first row ("notepad", "report") | 15-48 ms; the last change after 62 ms at most |
| one question to Everything | 5-10 ms for names that begin with the text, 50-70 ms for names that contain it |
| memory of the app with the option on | about 25-40 MB more; 80 MB after one search, 86 MB after 41 |
| handles after 1 and after 41 searches | 2271 and 2260 |

## Known limits

- Needs `integration.takeoverWinTab`, because it is the same hook. While an elevated window is in the foreground, Win+S opens
  Windows Search.
- Names only, not contents. Windows settings pages are not listed.
- Everything returns at most 1000 names per question, sorted by name. With a very short text the best file can be missing.
- The panel itself takes the click that closes it when it lands on its shadow.
