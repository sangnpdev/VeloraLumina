# ADR-022: "open prev" brings back the apps of the last Windows session

- Status: Accepted, part of the search panel (`session::capture`, `session::Restorer`, `integration.search`)
- Date: 2026-12-26
- Extends: ADR-021 (search panel), ADR-010 (moving windows between desktops)

## Context

After a shutdown every app has to be opened and put in its place by hand. Windows can only reopen apps that registered for it,
all at the same time, and without a say in the order. Wanted: one command that opens what was open, where it was, light apps
first, with a pause between them.

## Decision

1. **Saved when Windows ends the session, at no other time.** There is no timer and no list that is kept up to date. The app asks
   to be told first (`SetProcessShutdownParameters(0x3FF)`), so every other app is still open at `WM_QUERYENDSESSION`. A forced
   shutdown skips that question; then `WM_ENDSESSION` saves.
2. **One file, replaced each time**: `%LOCALAPPDATA%\MissionControl\session.json`, a few KB. It is written next to the old one
   and then takes its place, so a power cut leaves one of the two whole. With nothing open, or while a restore is under way, the
   old file stays.
3. **No titles and no command lines on the disk.** They can hold names of documents, addresses or passwords. A title is kept as a hash, which is
   enough to tell two windows of one app apart. The folders open in File Explorer are kept, they are what has to open again.
4. **What starts an app**: its app id if it is a packaged app or an installed web page; else the command its window gives for
   the taskbar (that is how a browser names its profile); else the program, or the program of the same name one folder up (apps
   that update into a folder per version). Programs that only run what they were told to (Java, Python, Node) are left out.
5. **Windows come back by the app, places by us.** Browsers made with Chromium are started with `--restore-last-session`; VS Code
   opens its own windows. We wait for the windows, give each one its place, monitor, state and desktop, and do that once more
   after the pause, because some apps put themselves back when they are ready.
6. **Order: browsers, then the others from light to heavy** by the memory they used. Known heavy ones (VS Code, Docker, IDEs, games) and
   all above 1 GB come last. The next app starts when the windows of the one before are there (at most 25 s, heavy ones
   60 s) and a pause is over (2 s, heavy ones 5 s).
7. **Nothing is opened twice.** An app that is already open is only put in its place. Apps that were in the notification area
   are started if they do not run. Choosing the command again stops the rest.

## Consequences

- The app leaves the shutdown first. If another app then cancels the shutdown, the app may have to be started again.
- Windows of programs running as administrator are started (Windows asks), but cannot be placed.
- What was open inside an app is up to that app. An unsaved document does not come back because of this.
- A crash or a power cut saves nothing: the command then opens the session before.
