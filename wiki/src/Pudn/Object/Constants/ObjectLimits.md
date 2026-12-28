---
type: module
path: "@root/src/Pudn/Object/Constants/ObjectLimits.pudu"
fidelity: Active
domain: "[[domain/Object]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Object & `.pudn` Limits

> /** @Pudn.Object.Constants.ObjectLimits — manifest limits, ID prefixes, and object validation codes */

## Purpose

Centralizes typed ID URI prefixes, max origin/rendezvous hint counts, bundle file count, share-link peer and relay caps (`MAX_LINK_PEERS` 8, `MAX_LINK_RELAYS` 4), and `PUDN3xxx` validation codes.

## Interface

### Signatures

```pudu
export const MAX_ORIGIN_HINTS: Int
export const MAX_RENDEZVOUS_HINTS: Int
export const MAX_SEEK_POINTS: Int
export const MAX_BUNDLE_FILES: Int
export const MAX_LINK_PEERS: Int
export const MAX_LINK_RELAYS: Int
export const PEER_ADDRESS_CHARACTERS: Str
export const CODE_BAD_FORMAT_VERSION: Str
export const CODE_BAD_MERKLE_ROOT: Str
export const CODE_BAD_LOGICAL_SIZE: Str
export const CODE_BAD_PUDN_EXTENSION: Str
export const CODE_EMPTY_OBJECT_ID: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT embed literal `"pudn:obj:"` or `PUDN3xxx` strings in manifest logic.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Cap origin hints per `.pudn` file?
  **A:** Yes — `MAX_ORIGIN_HINTS = 32` prevents oversized descriptor DoS.

## Referenced by

[[src/_MOC]] · [[domain/PudnFile]] · [[src/Pudn/Object/Link/ShareLink]]
