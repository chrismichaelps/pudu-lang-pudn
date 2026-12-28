---
type: module
path: "@root/src/Pudn/Sync/Revision/History.pudu"
fidelity: Active
domain: "[[domain/Feed]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.82
depth_status: DEEP
tags: [module, deep]
---

# Immutable Revision History & Tombstones

> /** @Pudn.Sync.Revision.History — immutable revision pointers, lineage, tombstones, and compaction */

## Purpose

Tracks immutable revisions of a logical mutable object, supporting explicit tombstones (deletion propagation) and retention compaction.

## Interface

### Signatures

```pudu
export type RevisionEntry = { revisionId: Str, objectId: Str, parentRevisionId: Option[Str], version: Int, tombstone: Bool, createdAtMs: Int } derives Show, Ord, Encode, Decode
export type RevisionHistory = { logicalId: Str, revisions: Array[RevisionEntry], deleted: Bool } derives Show, Ord, Encode, Decode
export type LwwValue = { key: Str, value: Str, timestampMs: Int, authorId: Str } derives Show, Ord, Encode, Decode
export type OrSet = { adds: Map[Str, Array[Str]], removes: Map[Str, Array[Str]] }
export fn create(logicalId: Str) -> RevisionHistory
export fn append(history: &RevisionHistory, entry: RevisionEntry) -> Fallible[RevisionHistory]
export fn compact(history: &RevisionHistory, keepLatest: Int) -> RevisionHistory
export fn mergeLww(left: &LwwValue, right: &LwwValue) -> LwwValue
export fn createOrSet() -> OrSet
export fn orAdd(set: &OrSet, element: Str, tag: Str) -> OrSet
export fn orRemove(set: &OrSet, element: Str) -> OrSet
export fn orMerge(left: &OrSet, right: &OrSet) -> OrSet
export fn orContains(set: &OrSet, element: Str) -> Bool
```

## Algorithm

Enforces strictly increasing `version` (`Error.RollbackDetected` on regression), updates `deleted` on tombstone revisions, and retains the newest `keepLatest` entries on compaction.

## Negative Logic (Prohibited Paths)

- Do NOT allow version regression in revision lineage.

## Depth

DEPTH 0.82 (DEEP).

## Grill Log

- **Q:** Preserve tombstone flag after compaction?
  **A:** Yes — `deleted` stays `true` even after older revisions are compacted.

## Referenced by

[[src/_MOC]] · [[domain/Feed]]
