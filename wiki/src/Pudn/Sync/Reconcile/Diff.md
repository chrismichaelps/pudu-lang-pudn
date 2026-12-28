---
type: module
path: "@root/src/Pudn/Sync/Reconcile/Diff.pudu"
fidelity: Active
domain: "[[domain/Feed]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.84
depth_status: DEEP
tags: [module, deep]
---

# Incremental Sync Diff & Reconciliation

> /** @Pudn.Sync.Reconcile.Diff — Merkleized revision summary comparison and missing-event diffing */

## Purpose

Compares compact Merkleized revision summaries between two peers before transferring payloads, computing the exact set of missing event/revision IDs and sync lag.

## Interface

### Signatures

```pudu
export type SyncSummary = { feedId: Str, eventCount: Int, indexMerkleRoot: Str, eventIds: Array[Str] } derives Show, Ord, Encode, Decode
export type SyncDelta = { inSync: Bool, missingLocally: Array[Str], missingRemotely: Array[Str], syncLag: Int } derives Show, Ord, Encode, Decode
export fn summarize(log: &FeedLog) -> SyncSummary
export fn diff(local: &SyncSummary, remote: &SyncSummary) -> SyncDelta
export fn bloomPrefilterMissing(localIds: &Array[Str], remoteIds: &Array[Str], bitCount: Int) -> Fallible[Array[Str]]
```

## Algorithm

Computes `Tree.buildRoot(&eventIds)` for root equality comparison; when roots differ, computes `missingLocally` and `missingRemotely` via hash-set lookup so only missing events are transferred.

## Negative Logic (Prohibited Paths)

- Do NOT transfer full event histories when `indexMerkleRoot` matches.

## Depth

DEPTH 0.84 (DEEP).

## Grill Log

- **Q:** Fast-path `diff` when `local.indexMerkleRoot == remote.indexMerkleRoot`?
  **A:** Yes — returns `SyncDelta{inSync: true, missingLocally: [], missingRemotely: [], syncLag: 0}` immediately.

## Referenced by

[[src/_MOC]] · [[domain/Feed]]
