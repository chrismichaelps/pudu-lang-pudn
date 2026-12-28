---
type: module
path: "@root/src/Pudn/Discovery/Schemas/DiscoverySchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Discovery Validation Schemas

> /** @Pudn.Discovery.Schemas.DiscoverySchemas — fluent validation schemas for signed provider records */

## Purpose

Validates `ProviderRecord` fields via `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn providerRecordSchema() -> Validator.Validator[ProviderRecord]
export fn enforceProviderRecord(record: &ProviderRecord) -> Fallible[ProviderRecord]
```

## Algorithm

Checks non-empty `peerId`, `tenantId`, `objectId`, positive TTL, and `endpoints.length() <= MAX_ENDPOINTS_PER_RECORD`.

## Negative Logic (Prohibited Paths)

- Do NOT accept unbounded endpoint arrays.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Require at least one endpoint on every `ProviderRecord`?
  **A:** Yes — `isWithin(endpoints.length(), 1, MAX_ENDPOINTS_PER_RECORD)`.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
