---
type: module
path: "@root/src/Pudn/Observability/Metrics/Registry.pudu"
fidelity: Active
domain: "[[domain/Exchange]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
aliases: [MetricsRegistry]
---

# Telemetry Metrics Registry & Transfer Economics

> /** @Pudn.Observability.Metrics.Registry — low-cardinality PUDN telemetry counters, gauges, and economics */

## Purpose

Tracks transfer bytes, verified bytes, origin vs peer bytes, cache hits/misses, active peers/transfers, connection failures, queue depth, stream buffer seconds, replica count, and sync lag; computes `originBytesSaved`, `peerContributionRatio`, `cacheHitRatio`, and `netSavings`.

## Interface

### Signatures

```pudu
export type CacheHitDenominator = | RequestWeighted | BlockWeighted | ByteWeighted derives Show, Ord, Encode, Decode
export type MetricsSnapshot = { ... } derives Show, Ord, Encode, Decode
export type EconomicsReport = { baselineOriginBytes: Int, actualOriginBytes: Int, peerBytes: Int, originBytesSavedRatio: Float64, peerContributionRatio: Float64, grossAvoidedCost: Float64, operatingCost: Float64, netSavings: Float64 } derives Show, Ord, Encode, Decode
export fn create() -> MetricsSnapshot
export fn recordTransfer(m: &MetricsSnapshot, peerBytes: Int, originBytes: Int, verifiedBytes: Int) -> MetricsSnapshot
export fn recordCacheAccess(m: &MetricsSnapshot, hit: Bool, byteCount: Int) -> MetricsSnapshot
export fn recordConnectionFailure(m: &MetricsSnapshot) -> MetricsSnapshot
export fn setOperationalGauges(m: &MetricsSnapshot, activePeers: Int, activeTransfers: Int, queueDepth: Int, bufferSeconds: Float64, replicaCount: Int, syncLag: Int) -> MetricsSnapshot
export fn originBytesSavedRatio(baselineOriginBytes: Int, actualOriginBytes: Int) -> Float64
export fn peerContributionRatio(m: &MetricsSnapshot) -> Float64
export fn cacheHitRatio(m: &MetricsSnapshot, mode: CacheHitDenominator) -> Float64
export fn economics(m: &MetricsSnapshot, baselineOriginBytes: Int, costPerGigabyte: Float64, operatingCost: Float64) -> EconomicsReport
```

## Algorithm

Immutable value updates returning fresh `MetricsSnapshot`; zero-denominator divisions safely return `0.0`.

## Negative Logic (Prohibited Paths)

- Do NOT count corrupt, duplicate, or unverified bytes in `verifiedBytesTotal`.

## Depth

DEPTH 0.85 (DEEP).

## Grill Log

- **Q:** Should `MetricsSnapshot` be immutable value-threaded?
  **A:** Yes — pure immutable snapshots are deterministic, trivially testable, and safe across concurrent tasks.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Observability/Constants/MetricNames]]
