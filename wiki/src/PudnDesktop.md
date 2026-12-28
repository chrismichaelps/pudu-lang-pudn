---
type: module
package: packages/desktop
tags: [module, desktop, webview]
---

# PudnDesktop

Mirror of `packages/desktop/src/PudnDesktop.pudu` and `packages/desktop/native/pudn_webview/` (`libpudn_webview`, ABI 1).

## Responsibilities

- Cross-platform Pudu-native desktop WebView FFI shell (macOS `WKWebView`, Linux `WebKitGTK`, Windows `WebView2`) without requiring macOS `.app` packaging or Apple code-signing certificates.
- Safe `fork()` + `execlp()` browser fallback on POSIX systems (CWE-78 command-injection defense).
- Hosts the local `PudnPlayer` verified HTTP `206` UI directly inside a lightweight native window.

## Referenced by

- [[src/_MOC]]
