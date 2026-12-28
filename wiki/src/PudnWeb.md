---
type: module
package: packages/web
tags: [module, web, webrtc]
---

# PudnWeb

Mirror of `packages/web/src/PudnWeb.pudu` and `packages/web/public/`.

## Responsibilities

- Zero-install browser instant-sharing web application (`index.html`, `sw.js`, `p2p.js`).
- Service Worker HTTP `206 Partial Content` byte-range proxy for progressive verified browser playback.
- WebRTC DataChannel peer exchange (`p2p.js`) backed by the local signaling broker (`/api/signal/post`, `/api/signal/poll`).
- Zero `innerHTML` interpolation (DOM `textContent` / `createElement` only, CWE-79 defense).

## Referenced by

- [[src/_MOC]]
- [[src/PudnDesktop]]
