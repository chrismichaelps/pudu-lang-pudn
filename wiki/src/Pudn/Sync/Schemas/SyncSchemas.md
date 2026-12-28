---
type: module
path: "@root/src/Pudn/Sync/Schemas/SyncSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Sync Validation Schemas

> /** @Pudn.Sync.Schemas.SyncSchemas — fluent validation schemas for signed causal feed events */

## Purpose

Validates `FeedEvent` invariants via `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn feedEventSchema() -> Validator.Validator[FeedEvent]
export fn enforceFeedEvent(event: &FeedEvent) -> Fallible[FeedEvent]
```

## Algorithm

Checks non-empty `feedId`, `authorId`, `eventId`, positive `authorSeq`, and positive `logicalClock`.

## Negative Logic (Prohibited Paths)

- Do NOT accept zero or negative sequence numbers.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Validate `schemaVersion >= 1`?
  **A:** Yes — enforces explicit event schema versioning.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
