---
type: module
path: "@root/src/Pudn/Discovery/Constants/DiscoveryLimits.pudu"
fidelity: Active
domain: "[[seams/Discovery]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Discovery Limits

> /** @Pudn.Discovery.Constants.DiscoveryLimits — record TTL bounds, rate limits, and discovery validation codes */

## Purpose

Defines max endpoints per peer record, max lookups per window, and `PUDN6xxx` validation codes.

## Interface

### Signatures

```pudu
export const MAX_ENDPOINTS_PER_RECORD: Int
export const MAX_PUBLISH_PER_WINDOW: Int
export const CODE_EMPTY_PEER_ID: Str
export const CODE_BAD_RECORD_TTL: Str
export const CODE_TOO_MANY_ENDPOINTS: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode discovery rate limits or record bounds.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Cap endpoints per peer record?
  **A:** `MAX_ENDPOINTS_PER_RECORD = 16` prevents amplification and oversized directory entries.

## Referenced by

[[src/_MOC]] · [[seams/Discovery]]
