---
type: module
path: "@root/src/Pudn/Storage/Cache/TenantCache.pudu"
fidelity: Active
domain: "[[domain/Tenant]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
---

# Tenant-Isolated Bounded Cache

> /** @Pudn.Storage.Cache.TenantCache — bounded tenant-scoped block cache with LRU/LFU/TTL/CostAware/Pinned eviction */

## Purpose

Enforces bounded storage memory budgets per cache instance while respecting tenant isolation, explicit pinning, TTL expiration, and selectable `EvictionKind` strategies.

## Interface

### Signatures

```pudu
export type CacheEntryMeta = { key: Str, tenantId: Str, digestHex: Str, byteLength: Int, lastAccessMs: Int, accessCount: Int, expiresAtMs: Option[Int], pinned: Bool } derives Show, Ord, Encode, Decode
export type TenantCache = { maxBytes: Int, eviction: EvictionKind, store: BlockStore, meta: Map[Str, CacheEntryMeta], order: Array[Str] }
export fn create(maxBytes: Int, eviction: EvictionKind) -> Fallible[TenantCache]
export fn put(cache: &TenantCache, tenantId: Str, expectedDigestHex: Str, payload: &Bytes, nowMs: Int, ttlMs: Option[Int], pinned: Bool) -> Fallible[TenantCache]
export fn get(cache: &TenantCache, tenantId: Str, digestHex: Str, nowMs: Int) -> Fallible[(TenantCache, Bytes)]
export fn pin(cache: &TenantCache, tenantId: Str, digestHex: Str) -> Fallible[TenantCache]
export fn unpin(cache: &TenantCache, tenantId: Str, digestHex: Str) -> Fallible[TenantCache]
export fn usedBytes(cache: &TenantCache) -> Int
```

## Algorithm

Verifies payload via `BlockStore.putVerified`; when `usedBytes + payloadLen > maxBytes`, selects victim entries according to `cache.eviction` (skipping `pinned == true`) until capacity suffices or returns `Error.ResourceExhausted`.

## Negative Logic (Prohibited Paths)

- Do NOT evict pinned entries.
- Do NOT return expired entries.

## Depth

DEPTH 0.86 (DEEP).

## Grill Log

- **Q:** What happens when a single block exceeds `maxBytes`?
  **A:** Refuse immediately with `Error.ResourceExhausted` without evicting existing entries.

## Referenced by

[[src/_MOC]] · [[seams/BlockStore]] · [[domain/Tenant]]
