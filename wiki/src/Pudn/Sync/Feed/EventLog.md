---
type: module
path: "@root/src/Pudn/Sync/Feed/EventLog.pudu"
fidelity: Active
domain: "[[domain/Feed]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.90
depth_status: DEEP
tags: [module, deep]
---

# Signed Causal Event Feed

> /** @Pudn.Sync.Feed.EventLog — signed causal event feeds, ordering/conflict strategies, idempotency, and gap detection */

## Purpose

Implements signed append-only event feeds with cryptographic parent references, Lamport logical clocks, monotonic per-author sequence numbers, `OrderKind` and `ConflictStrategyKind` Factory tables, idempotent duplicate suppression, rollback detection, and missing-parent gap detection.

## Interface

### Signatures

```pudu
export type OrderKind = | Total | PerAuthor | Causal | Timestamp | ApplicationDefined derives Show, Ord, Encode, Decode
export type ConflictStrategyKind = | SingleWriter | CausalMerge | AppendOnly | CustomDriver derives Show, Ord, Encode, Decode
export type FeedEvent = { eventId: Str, feedId: Str, authorId: Str, authorKeyHex: Str, authorSeq: Int, logicalClock: Int, parentIds: Array[Str], schemaVersion: Int, payloadHex: Str, tombstone: Bool, signatureHex: Str } derives Show, Ord, Encode, Decode
export type FeedLog = { feedId: Str, order: OrderKind, conflict: ConflictStrategyKind, events: Array[FeedEvent], seenIds: Map[Str, Bool], authorSeqs: Map[Str, Int], maxRetention: Int }
export fn orderSpec(kind: OrderKind) -> OrderSpec
export fn conflictSpec(kind: ConflictStrategyKind) -> ConflictSpec
export fn createFeed(feedId: Str, order: OrderKind, conflict: ConflictStrategyKind, maxRetention: Int) -> FeedLog
export fn signEvent(seedHex: Str, feedId: Str, authorId: Str, authorKeyHex: Str, authorSeq: Int, logicalClock: Int, parentIds: Array[Str], schemaVersion: Int, payload: &Bytes, tombstone: Bool) -> Fallible[FeedEvent]
export fn applyEvent(log: &FeedLog, event: &FeedEvent, root: &TrustRoot) -> Fallible[FeedLog]
export fn replayFrom(log: &FeedLog, cursorIndex: Int) -> (Int, Array[FeedEvent])
export fn detectMissingParents(log: &FeedLog) -> Array[Str]
```

## Algorithm

Verifies trust root + Ed25519 signature (`DOMAIN_FEED_EVENT`), silently deduplicates identical `eventId` (idempotent delivery), rejects `authorSeq <= lastSeq` for a new event ID (`Error.RollbackDetected`), enforces `maxRetention` compaction, and scans `parentIds` to report any missing causal ancestors for gap repair.

## Negative Logic (Prohibited Paths)

- Do NOT accept unsigned events or author sequence regressions.

## Depth

DEPTH 0.90 (DEEP).

## Grill Log

- **Q:** Should duplicate delivery of an already-applied `eventId` succeed idempotently?
  **A:** Yes — spec Section 9 explicitly mandates idempotent duplicate delivery via stable event identifiers.

## Referenced by

[[src/_MOC]] · [[domain/Feed]]
