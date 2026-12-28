---
type: module
path: "@root/src/Pudn.pudu"
fidelity: Active
domain: "[[domain/PudnFile]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
aliases: [Pudn]
---

# PUDN Package Entry Facade

> /** @Pudn — top-level public facade for the Pudu Data Network (PUDN) substrate */

## Purpose

Exposes the package version, accelerator capability report, default node configuration, node startup, publish, `.pudn` descriptor I/O, `pudn://` share links, retrieval, progressive streaming, and erasure parity helpers from one entry import `import Pudn`.

## Interface

### Signatures

```pudu
export const VERSION: Str
export fn accelInfo() -> AccelInfo
export fn defaultConfig(peerId: Str, tenantId: Str, seedHex: Str) -> NodeConfig
export fn start(config: NodeConfig, trustedKeys: Array[Str], nowMs: Int) -> Fallible[PudnNode]
export fn writePudnFile(path: Str, descriptor: &PudnDescriptor) -> Fallible[()]
export fn readPudnFile(path: Str, root: &TrustRoot, nowMs: Int) -> Fallible[PudnDescriptor]
export fn shareLink(descriptor: &PudnDescriptor) -> Str
```

## Algorithm

Thin public facade delegating to `Pudn.Node.Runtime`, `Pudn.Object.PudnFile.Descriptor`, and `Pudn.Native.Bridge.Accel`.

## Negative Logic (Prohibited Paths)

- Do NOT place protocol logic inside the entry facade.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Keep `Pudn.pudu` concise and focused on the top-level user journey?
  **A:** Yes — callers either `import Pudn` for common flows or import individual lower units directly for custom orchestration.

## Referenced by

[[src/_MOC]] · [[00-INDEX]]
