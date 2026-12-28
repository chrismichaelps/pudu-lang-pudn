---
type: module
path: "@root/src/Pudn/Core/Constants/Limits.pudu"
fidelity: Active
domain: "[[domain/Block]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.82
depth_status: DEEP
tags: [module, deep]
aliases: [Limits]
---

# Limits

> /** @Pudn.Core.Constants.Limits — protocol bounds, sizes, domain tags, and default thresholds */

## Purpose

Centralizes all protocol constants, `.pudn` file extension and format version, domain-separation prefixes, block/frame/window bounds, scoring weights, and quarantine limits so zero magic values exist in logic or comparisons.

## Interface

### Signatures

```pudu
export const PROTOCOL_VERSION: Int
export const PUDN_FILE_EXTENSION: Str
export const PUDN_FILE_FORMAT_VERSION: Int
export const MIN_BLOCK_BYTES: Int
export const DEFAULT_BLOCK_BYTES: Int
export const MAX_BLOCK_BYTES: Int
export const MAX_MANIFEST_BYTES: Int
export const MAX_FRAME_BYTES: Int
export const MAX_CONCURRENT_REQUESTS: Int
export const DEFAULT_LOOKAHEAD_BLOCKS: Int
export const SHA256_HEX_LENGTH: Int
export const ED25519_KEY_BYTES: Int
export const ED25519_SIGNATURE_BYTES: Int
export const MAX_CORRUPT_STRIKES: Int
export const DEFAULT_RECORD_TTL_MS: Int
export const DEFAULT_LEASE_TTL_MS: Int
export const DEFAULT_LEASE_GRACE_MS: Int
export const DOMAIN_OBJECT: Str
export const DOMAIN_MANIFEST: Str
export const DOMAIN_BLOCK: Str
export const DOMAIN_REVISION: Str
export const DOMAIN_MERKLE_LEAF: Str
export const DOMAIN_MERKLE_NODE: Str
export const DOMAIN_MERKLE_EMPTY: Str
export const DOMAIN_SIGNATURE: Str
export const DOMAIN_CAPABILITY: Str
export const DOMAIN_RECORD: Str
export const DOMAIN_HANDSHAKE: Str
export const DOMAIN_FEED_EVENT: Str
export const DOMAIN_RECEIPT: Str
```

## Algorithm

Pure `export const` declarations anchored to normative bounds.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode numeric bounds or domain tags outside `Constants` tiers.

## Depth

DEPTH 0.82 (DEEP). Eliminates magic values across the entire protocol.

## Grill Log

- **Q:** What default block size balances streaming latency and Merkle metadata overhead?
  **A:** 256 KiB (`262144` bytes) default, configurable between 1 KiB (`1024`) and 4 MiB (`4194304`). _Rejected:_ 16 MiB (excessive time-to-first-verified-byte).

## Referenced by

[[src/_MOC]] · [[decisions/ADR-0001-pudn-file-format]]
