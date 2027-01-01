# PUDN desktop

PUDN is a desktop app for sharing files and downloading them over the PUDN network. It is written in Pudu on `Std.Desktop`, and it runs the PUDN engine through the SDK package in [`packages/sdk`](../sdk/README.md). The page is in `frontend/` (HTML, CSS, and plain JavaScript modules).

## Build

Build the macOS app and disk image:

```bash
bash packages/desktop/bundle.sh
```

This script works on macOS only. It writes `dist/macos/PUDN.app` and `dist/macos/PUDN-0.1.0.dmg`. The app carries its own engine library in `Contents/Frameworks/`.

The app is signed for this computer only. To sign for other computers, set `SIGN_IDENTITY` to a Developer ID signing identity. Without one, other people's Macs show a warning when they open the app.

## Use

- **Add:** press the + button and paste a `pudn://` link, or choose files or a folder. You can also drop files on the window, or open a `pudn://` link or a `.pudn` file from the system. On macOS, double-clicking a `.pudn` file opens it in the app, whether the app is closed or already running, and the files show the red PUDN eye as their icon.
- **Library:** each item is a row with its name, a checkbox that pauses or resumes it, its state, progress, sizes, peers, and speeds. Buttons on the row are Copy link, More, Play, and Remove. A row expands to its files. A single file can be skipped or downloaded from there.
- **Player:** plays while the file downloads. It has seeking, speed, volume, full screen, and next and previous file. Subtitles come from `.srt` or `.vtt` files shared with the video. While a video plays but its picture does not move because the peers are too slow, the player shows "Getting this part" with the download speed, and it continues by itself.
- **Keyboard:** see Help > Keyboard Shortcuts.
- **Settings:** the download folder, download and upload speed limits, and two network switches: **Let people find what I share** and **Relay or entry point, to meet people outside this network**. The switch **Leave out where photos and films were taken** is on by default and applies to what is shared from then on. A row in the library then says **Place left out** when files had a place removed, or **Place not checked** when a file could not be checked; the file is still shared in that case. When a link is copied for such an item, the copy note says that PUDN could not check whether it shows where the item was taken. The settings panel shows the network state. The two network switches apply the next time PUDN opens.
- **Developer tools:** View > Developer Tools (Command-Option-I) opens the panel over the library or the player, and a player keeps playing. The menu item Watch blocks on a library row opens the panel on that object, and when something is playing the panel opens on that object. The back button, the same menu item, or Escape closes it, and a closed panel asks for nothing. The panel shows Live, Overview, Peers, Blocks, Files and Profiler, with the real traffic of the app's own engine. Save and Save without names ask for a place with the system's dialog, and Open a recording opens a recording saved anywhere, including one saved in the browser extension, since the format is the same. The panel is not a copy: `frontend/tools` holds links to the extension's panel and icons, and the bundler packs the files behind them. The page side is `frontend/js/tools.js`, and the commands are `activity` and `saveRecording` in `src/PudnDesktop/Commands.pudu`.
- **Files from others:** PUDN opens a finished file only when it is media or a document. It never opens programs or scripts.

## Library

The library page draws one wide row for each item, and only the rows near the visible part are on the page, as `frontend/js/span.js` decides. File lists show 200 files at a time. The page asks the command `changes` for what has changed since its last report. Measured with the real application and 5000 items, the application took about 1.8 s of processor time to start, and about 1 to 2 % of one processor when idle.

## Managing downloads

The application lets the person choose files before a download begins, set the priority of files, and change the order of waiting downloads. Settings can say how many seconds a download may wait without progress while others wait. Speed limits can be set for all downloads or for one, and a slower speed can be set by hand or at set hours. A goal, given as a ratio or a time, stops sharing when it is reached. Files can be checked again and moved to another folder, and each object can carry a label. The library can be searched and sorted, several items can be chosen at once, and the details of an item show its block map and its sources. A watched folder adds the `.pudn` files that appear in it, and notices report what happened.

The panel Send and receive shows sending and receiving side by side. Below them are the open codes, the people met before, and the person's own devices. People are named in words only. Channels can be published and followed from the same application.

## Develop

Run these from `packages/desktop`. The engine variable `PUDN_ENGINE` names the engine library file. Build the SDK engine first with `bash packages/sdk/native/pudn_sdk/build.sh`.

- `PUDN_DESKTOP_HOME` moves everything the app keeps (state, preferences, posters) into another folder.
- `PUDN_ENGINE` names the engine library file, for example `$PWD/../sdk/native/pudn_sdk/libpudn_sdk.dylib`.
- `src/Main.pudu` starts the app. The modules are in `src/PudnDesktop/`. The page is in `frontend/`.
- `pudu-desktop.toml` sets the app name, identifier, version, and URL scheme (`pudn`).

## Other platforms and editors

On Linux, `packages/desktop/linux/install-file-type.sh` teaches the desktop what a `.pudn` file is and how it looks, for the current user only. Run it with `--remove` to undo it. The script installs the file type defined in `pudn.xml` in the same folder. The editor extension in `packages/editors/vscode` gives `.pudn` files a language and the PUDN icon in Visual Studio Code. Windows is not packaged, so no installer exists for it.

## Tests

```bash
PUDN_ENGINE=$PWD/../sdk/native/pudn_sdk/libpudn_sdk.dylib pudu test test
node --test test/frontend/page.test.mjs
```

The first command runs the Pudu tests in `test/PudnDesktop/`. The second checks the page in `test/frontend/`, including the rows of the library in `test/frontend/span.test.mjs`.

## Limits

- The macOS bundle is the only packaged build. `bundle.sh` does not run on other systems.
- Windows is not packaged, and the app has not been tried on Windows or Linux.
- The application does not keep the computer awake and does not start at login, because the application framework offers neither.
- Other people's Macs warn about the app unless it is signed with `SIGN_IDENTITY`.
- Network and relay settings apply at the next start, not at once.
- Files from others open only when they are media or documents.
- A file that could not be checked is still shared when the switch is on, together with any place it names, and the row says so. GIF, WebM, Matroska, AVI, and other pictures and films that are not supported cannot be checked. A film with a recorded track of positions (telemetry) cannot be checked either. Subtitle tracks and unknown metadata tracks inside films are not recognised as places.
- `src/PudnDesktop.pudu`, `src/PudnDesktop/Native/Bridge/WebView.pudu`, and `native/pudn_webview/` are an earlier WebView shell. The app does not use them.
