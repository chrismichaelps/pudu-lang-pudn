---
type: module
package: packages/desktop
tags: [module, desktop]
---

# PudnDesktop

The PUDN desktop app, written in Pudu on `Std.Desktop` over the SDK package (`packages/sdk`). Sources are in `packages/desktop/src/`, the page in `packages/desktop/frontend/`.

## Responsibilities

- `Main`: starts the app. Calls `Shell.run` with `Places.standard()`.
- `PudnDesktop.Wire`: the JSON shapes exchanged with the page (library items, files, preferences, requests).
- `PudnDesktop.Intake`: tells apart a `pudn://` link, a `.pudn` descriptor, and a local file or folder.
- `PudnDesktop.Places`: the folders the app keeps (`PUDN_DESKTOP_HOME` moves them), saved preferences, and posters.
- `PudnDesktop.Desk`: the open SDK session and every library action (add, pause, resume, select files, remove, open a file).
- `PudnDesktop.Commands`: the calls the page may make, by name, and the events sent to it. The command `changes` brings the changes of the session to the page.
- `PudnDesktop.Shell`: the window, its menu, file drop, deep links, and the page security policy.
- `PudnDesktop.Native.Opened`: collects the files the system asks the app to open, through the native library `pudn_open` (`native/pudn_open/open_files.c`), which is bound by symbol lookup and `dlopen`.
- Network settings: two switches, "Let people find what I share" and "Relay or entry point, to meet people outside this network". The settings panel shows the network state. Both apply at the next start.

## Dependencies

Ordered from the bottom up:

1. `Wire`, `Intake`, and `Native.Opened` (no desktop modules)
2. `Places` (uses `Wire`)
3. `Desk` (uses `Intake`, `Places`, `Wire`)
4. `Commands` (uses `Desk`, `Intake`, `Places`, `Wire`)
5. `Shell` (uses `Commands`, `Desk`, `Intake`, `Native.Opened`, `Places`, `Wire`)
6. `Main` (uses `Places`, `Shell`)

## Legacy shell

`src/PudnDesktop.pudu` and `src/PudnDesktop/Native/Bridge/WebView.pudu` bind the native library in `native/pudn_webview/` (`libpudn_webview`, ABI 1). Neither is imported by `Main` or by `Shell`; `Shell` imports the Pudu standard module `Std.Desktop.Webview`, which is a different thing.

## Library rendering

The library page draws one wide row for each item, and only the rows near the visible part are on the page, as the module `js/span.js` decides. File lists show 200 files at a time. The tests of this behaviour are in `test/frontend/span.test.mjs`. Measured with the real application and 5000 items, the application took about 1.8 s of processor time to start, and it used about 1 to 2 % of one processor when idle.

## Managing downloads

The application lets the person choose files before a download begins, set the priority of files, and change the order of waiting downloads. Speed limits can be set for all downloads or for one, and a slower speed can be set by hand or at set hours. A goal, given as a ratio or a time, stops sharing when it is reached. Files can be checked again and moved to another folder, and each object can carry a label. The library can be searched and sorted, several items can be chosen at once, and the details of an item show its block map and its sources. A watched folder adds the `.pudn` files that appear in it, and notices report what happened. Settings hold how long a download may wait without progress, from 0 to 86400 seconds, where 0 is the usual wait. In the running application the field `Seconds a download may wait without progress` was empty with the placeholder Usual, and after 45 was saved in the preferences the same field showed 45. The desktop test saves patience 45, reads it back, and refuses 86401. The library item carries `label`, `turn`, `uploadedBytes`, `addedAt`, `finishedAt`, `checkedBytes`, `downloadLimit`, `uploadLimit`, `ownGoal`, `goalRatio`, `goalSeconds`, and `goalMet`.

The panel Send and receive shows sending and receiving side by side. Below them are the open codes, the people met before, and the person's own devices. People are named in words only. The people list shows Remove for a device of a circle this app keeps, and removal gives the circle a new link. Channels can be published and followed from the same application.

## Referenced by

- [[src/_MOC]]
