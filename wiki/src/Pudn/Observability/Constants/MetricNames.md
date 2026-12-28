---
type: module
path: "@root/src/Pudn/Observability/Constants/MetricNames.pudu"
fidelity: Active
domain: "[[domain/Exchange]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
aliases: [MetricNames]
---

# Metric Names

> /** @Pudn.Observability.Constants.MetricNames — canonical low-cardinality PUDN telemetry metric names */

## Purpose

Defines every standard PUDN telemetry metric identifier as an exported constant.

## Interface

### Signatures

```pudu
export const TRANSFER_BYTES_TOTAL: Str
export const VERIFIED_BYTES_TOTAL: Str
export const ORIGIN_BYTES_TOTAL: Str
export const PEER_BYTES_TOTAL: Str
export const CACHE_HIT_RATIO: Str
export const ACTIVE_PEERS: Str
export const ACTIVE_TRANSFERS: Str
export const TRANSFER_DURATION_MS: Str
export const FIRST_BYTE_DURATION_MS: Str
export const VERIFICATION_DURATION_MS: Str
export const CONNECTION_FAILURES_TOTAL: Str
export const SCHEDULER_QUEUE_DEPTH: Str
export const STREAM_BUFFER_SECONDS: Str
export const REPLICA_COUNT: Str
export const SYNC_LAG: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT attach high-cardinality labels (raw object IDs, user IDs, peer IDs) to metric series.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** How should cache hit ratio denominator be disambiguated?
  **A:** Explicit `CacheHitDenominator` sum type (`RequestWeighted`, `BlockWeighted`, `ByteWeighted`).

## Referenced by

[[src/_MOC]] · [[src/Pudn/Observability/Metrics/Registry]]
