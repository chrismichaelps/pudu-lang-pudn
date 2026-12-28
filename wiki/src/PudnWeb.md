---
type: module
package: packages/web
tags: [module, web, webrtc]
---

# PudnWeb

Mirror of `packages/web/src/PudnWeb.pudu` and `packages/web/public/`.

## Responsibilities

- Zero-install browser instant-sharing web application (`index.html`, `app.js`, `sw.js`, `p2p.js`).
- Service Worker HTTP `206 Partial Content` byte-range playback for progressive verified browser playback. The old `?gateway=` proxy route was removed for security.
- Browsers exchange blocks over WebRTC DataChannels (`p2p.js`). They meet through the local gateway's `/api/signal` routes (`/api/signal/post`, `/api/signal/poll`). No outside server is contacted.
- The gateway sees only a hash of the link's root. Both pages prove they hold the link before connecting. A `?gateway=` address outside this computer needs the user's confirmation.
- `pudn-format.js` is a copy of `packages/sdk/js/src/format.js`, made by `packages/web/sync-format.sh`. A test keeps the two equal.
- Share links are built with `PudnWeb.shareLink(merkleRootHex, metaHex, name)`, so they carry the `root` and `meta` commitments described in [[src/Pudn/Object/Link/ShareLink]].
- Zero `innerHTML` interpolation (DOM `textContent` / `createElement` only, CWE-79 defense).

## Limits

- The page must be served from this computer or localhost, and both browsers must reach the same gateway.
- Browser and native sessions do not transfer to each other directly. Native sessions are described in [[src/PudnSdk]].

## Referenced by

- [[src/_MOC]]
- [[src/PudnDesktop]]
- [[src/PudnSdk]]
