---
type: module
path: "@root/src/Pudn/Transport/Constants/WireLimits.pudu"
fidelity: Active
domain: "[[seams/Transport]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Wire Protocol Limits

> /** @Pudn.Transport.Constants.WireLimits — frame magic, replay skew window, stream limits, and wire validation codes */

## Purpose

Centralizes wire magic string, max clock skew for replay protection, max streams per connection, and `PUDN5xxx` validation codes.

## Interface

### Signatures

```pudu
export const FRAME_MAGIC: Str
export const MAX_HANDSHAKE_SKEW_MS: Int
export const MAX_STREAMS_PER_CONN: Int
export const CODE_BAD_FRAME_MAGIC: Str
export const CODE_BAD_FRAME_VERSION: Str
export const CODE_BAD_ENDPOINT: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode wire magic or skew bounds in framing or handshake code.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** What replay skew window balances clock drift and replay defense?
  **A:** 60,000 ms (60 seconds) combined with explicit seen-nonce tracking.

## Referenced by

[[src/_MOC]] · [[seams/Transport]]
