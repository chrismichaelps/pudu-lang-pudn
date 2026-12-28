---
type: moc
tags: [moc, module]
aliases: [Source MOC]
---

# Source Tree Mirror (`wiki/src/`)

Mirror of the 5-package Pudu workspace (`packages/core`, `packages/player`, `packages/sdk`, `packages/web`, `packages/desktop`).

## Workspace Packages

- [[src/Pudn]] (`packages/core/src/Pudn.pudu`) — 10-layer core protocol substrate + `libpudn_accel` ABI 6
  - [[src/Pudn/Node/Runtime]] — Node runtime orchestrator
- [[src/PudnPlayer]] (`packages/player/src/PudnPlayer.pudu`) — Universal C11 verified player, `pudn_node`, and P0–P5 security labs
- [[src/PudnSdk]] (`packages/sdk/src/PudnSdk.pudu`) — Pudu SDK that runs the `libpudn_sdk` ABI 1 engine in-process (`PudnSdk`, `PudnSdk.Session`, `PudnSdk.Relay`, `PudnSdk.Problem`, `PudnSdk.Model`, `PudnSdk.Native.Engine`, and `PudnSdk.Client` for a running `pudn` session); also the `pudn` command and JavaScript `@chrismichaelps/pudn`
  - [[src/Pudn/Object/Link/ShareLink]] — `pudn://v1/` share links (content-pinned `root` and `meta`, peer and relay hints)
  - [[src/Pudn/Object/PudnFile/Portable]] — portable multi-file `.pudn` descriptor
- [[src/PudnWeb]] (`packages/web/src/PudnWeb.pudu`) — Browser instant-sharing app, Service Worker Range playback, and WebRTC `p2p.js`
- [[src/PudnDesktop]] (`packages/desktop/src/PudnDesktop.pudu`) — Cross-platform native `libpudn_webview` FFI desktop shell

## Core Units

- **Layer 0:** `Pudn.Core`, `Pudn.Native`, `Pudn.Observability`
- **Layer 1:** `Pudn.Security`
- **Layer 2:** `Pudn.Block`, `Pudn.Object`
- **Layer 3:** `Pudn.Storage`
- **Layer 4:** `Pudn.Transport`
- **Layer 5:** `Pudn.Discovery`
- **Layer 6:** `Pudn.Exchange`, `Pudn.Stream`, `Pudn.Sync`
- **Layer 7:** `Pudn.Control`
- **Layer 8:** `Pudn.Coding`
- **Layer 9:** `Pudn` (Entry facade)

## Referenced by

- [[00-INDEX]]
