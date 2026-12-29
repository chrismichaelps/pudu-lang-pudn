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
- **Player:** plays while the file downloads. It has seeking, speed, volume, full screen, and next and previous file. Subtitles come from `.srt` or `.vtt` files shared with the video.
- **Keyboard:** see Help > Keyboard Shortcuts.
- **Settings:** the download folder, download and upload speed limits, and two network switches: **Let people find what I share** and **Relay or entry point, to meet people outside this network**. The settings panel shows the network state. Both apply the next time PUDN opens.
- **Files from others:** PUDN opens a finished file only when it is media or a document. It never opens programs or scripts.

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

The first command runs the Pudu tests in `test/PudnDesktop/`. The second checks the page in `test/frontend/`.

## Limits

- The macOS bundle is the only packaged build. `bundle.sh` does not run on other systems.
- Windows is not packaged, and the app has not been tried on Windows or Linux.
- Other people's Macs warn about the app unless it is signed with `SIGN_IDENTITY`.
- Network and relay settings apply at the next start, not at once.
- Files from others open only when they are media or documents.
- `src/PudnDesktop.pudu`, `src/PudnDesktop/Native/Bridge/WebView.pudu`, and `native/pudn_webview/` are an earlier WebView shell. The app does not use them.
