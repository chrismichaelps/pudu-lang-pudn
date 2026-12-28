---
type: module
path: "@root/src/Pudn/Storage/Store/BlockStore.pudu"
fidelity: Active
domain: "[[seams/BlockStore]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
seam: "[[seams/BlockStore]]"
depth_score: 0.88
depth_status: DEEP
tags: [module, deep]
---

# Verifying Block Store

> /** @Pudn.Storage.Store.BlockStore — tenant-partitioned verifying block store with explicit BlockState tracking */

## Purpose

Stores and retrieves verified blocks partitioned by `(tenantId, digestHex)`, verifying every incoming payload against `expectedDigestHex` before persisting and supporting filesystem block persistence for crash-resumable transfers.

## Interface

### Signatures

```pudu
export type StoredBlock = { tenantId: Str, digestHex: Str, state: BlockState, byteLength: Int, payload: Bytes }
export type BlockStore = { entries: Map[Str, StoredBlock], totalBytes: Int }
export fn create() -> BlockStore
export fn partitionKey(tenantId: Str, digestHex: Str) -> Str
export fn putVerified(store: &BlockStore, tenantId: Str, expectedDigestHex: Str, payload: &Bytes) -> Fallible[BlockStore]
export fn getVerified(store: &BlockStore, tenantId: Str, digestHex: Str) -> Fallible[Bytes]
export fn hasBlock(store: &BlockStore, tenantId: Str, digestHex: Str) -> Bool
export fn removeBlock(store: &BlockStore, tenantId: Str, digestHex: Str) -> BlockStore
export fn saveBlockFile(dirPath: Str, digestHex: Str, payload: &Bytes) -> Fallible[Str]
export fn loadBlockFile(dirPath: Str, expectedDigestHex: Str) -> Fallible[Bytes]
```

## Algorithm

Keys every block by `tenantId + "::" + digestHex` so cross-tenant existence cannot be probed. `putVerified` runs `Verifier.verifyBlock` first; `getVerified` re-checks `Lifecycle.isReadable(entry.state)` and returns `Error.NotFound` uniformly for missing or cross-tenant blocks.

## Negative Logic (Prohibited Paths)

- Do NOT persist or return unverified bytes.
- Do NOT allow tenant A to read tenant B's cached block.

## Depth

DEPTH 0.88 (DEEP).

## Grill Log

- **Q:** Should `loadBlockFile` re-verify disk bytes on load?
  **A:** Yes — detects silent disk corruption before resuming a transfer.

## Referenced by

[[src/_MOC]] · [[seams/BlockStore]]
