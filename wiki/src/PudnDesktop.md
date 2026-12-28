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
- `PudnDesktop.Commands`: the calls the page may make, by name, and the events sent to it.
- `PudnDesktop.Shell`: the window, its menu, file drop, deep links, and the page security policy.
- Network settings: two switches, "Let people find what I share" and "Relay or entry point, to meet people outside this network". The settings panel shows the network state. Both apply at the next start.

## Dependencies

Ordered from the bottom up:

1. `Wire` and `Intake` (no desktop modules)
2. `Places` (uses `Wire`)
3. `Desk` (uses `Intake`, `Places`, `Wire`)
4. `Commands` (uses `Desk`, `Intake`, `Places`, `Wire`)
5. `Shell` (uses `Commands`, `Desk`, `Intake`, `Places`, `Wire`)
6. `Main` (uses `Places`, `Shell`)

## Legacy shell

`src/PudnDesktop.pudu`, `src/PudnDesktop/Native/Bridge/WebView.pudu`, and `native/pudn_webview/` are an earlier WebView shell (`libpudn_webview`, ABI 1). The app does not use them.

## Referenced by

- [[src/_MOC]]
