---
type: module
path: "@root/src/Pudn/Storage/Schemas/StorageSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Storage Validation Schemas

> /** @Pudn.Storage.Schemas.StorageSchemas — fluent validation schemas for replication policies */

## Purpose

Validates `ReplicationPolicy` bounds through `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn replicationPolicySchema() -> Validator.Validator[ReplicationPolicy]
export fn enforceReplicationPolicy(policy: &ReplicationPolicy) -> Fallible[ReplicationPolicy]
```

## Algorithm

Checks `desiredReplicas` in `[1, MAX_REPLICATION_FACTOR]` and `minDistinctDomains` in `[1, desiredReplicas]`.

## Negative Logic (Prohibited Paths)

- Do NOT allow `minDistinctDomains > desiredReplicas`.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Enforce `minDistinctDomains <= desiredReplicas`?
  **A:** Yes — an impossible domain constraint must be rejected at configuration time.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
