---
type: moc
tags: [moc, module]
aliases: [Source MOC]
---

# Source Tree Mirror (`wiki/src/`)

Mirror of the 4-package Pudu workspace (`packages/core`, `packages/player`, `packages/sdk`, `packages/desktop`). The other directories under `packages/` carry no `pudu.toml` and are not Pudu workspace packages.

## Workspace Packages

- [[src/Pudn]] (`packages/core/src/Pudn.pudu`) — 10-layer core protocol substrate + `libpudn_accel` ABI 6
  - [[src/Pudn/Node/Runtime]] — Node runtime orchestrator
- [[src/PudnPlayer]] (`packages/player/src/PudnPlayer.pudu`) — Universal C11 verified player, `pudn_node`, and P0–P5 security labs
- [[src/PudnSdk]] (`packages/sdk/src/PudnSdk.pudu`) — Pudu SDK that runs the `libpudn_sdk` ABI 7 engine in-process (`PudnSdk`, `PudnSdk.Session`, `PudnSdk.Relay`, `PudnSdk.Problem`, `PudnSdk.Model`, `PudnSdk.Native.Engine`, and `PudnSdk.Client` for a running `pudn` session); also the `pudn` command and JavaScript `@chrismichaelps/pudn`
  - [[src/Pudn/Object/Link/ShareLink]] — `pudn://v1/` share links (content-pinned `root` and `meta`, peer and relay hints)
  - [[src/Pudn/Object/PudnFile/Portable]] — portable multi-file `.pudn` descriptor
  - [[src/PudnSdk/Sending]] — sending by code, link, or contact (`PudnSdk.Sending`, `pudn send`, `pudn receive`)
- [[src/PudnDesktop]] (`packages/desktop/src/Main.pudu`) — PUDN desktop app on `Std.Desktop` over the SDK; it calls the native library `pudn_open` for files opened from the system, and the older `pudn_webview` library remains in the tree but is reached only through `PudnDesktop.pudu`, which the entry point does not import.
- [[src/PudnLab]] (`packages/lab`) — C11 simulation and security laboratory, the `pssl` command; a standalone package that drives real programs through adapters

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
