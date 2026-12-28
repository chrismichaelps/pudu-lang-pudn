---
type: module
path: "@root/src/Pudn/Exchange/Scoring/ProviderScore.pudu"
fidelity: Active
domain: "[[domain/Exchange]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.88
depth_status: DEEP
tags: [module, deep]
---

# Multi-Factor Provider Cost Scorer

> /** @Pudn.Exchange.Scoring.ProviderScore — expected completion cost model and peer quarantine circuit breaker */

## Purpose

Scores candidate providers by `estimated_cost = transfer_time + latency_penalty + queue_penalty + failure_risk + policy_cost + locality_penalty`, enforces quarantine at `MAX_CORRUPT_STRIKES`, and sorts authorized eligible providers by lowest expected completion cost.

## Interface

### Signatures

```pudu
export type ProviderMetrics = { peerId: Str, tier: TopologyTier, rttMs: Float64, throughputBps: Float64, queueDepth: Int, failureRate: Float64, corruptStrikes: Int, sourceCostTier: Float64, authorized: Bool } derives Show, Ord, Encode, Decode
export type ScoredProvider = { metrics: ProviderMetrics, estimatedCostMs: Float64 } derives Show, Ord, Encode, Decode
export fn isQuarantined(metrics: &ProviderMetrics) -> Bool
export fn score(metrics: &ProviderMetrics, blockBytes: Int) -> Float64
export fn rankEligible(candidates: &Array[ProviderMetrics], blockBytes: Int) -> Array[ScoredProvider]
```

## Algorithm

Filters out unauthorized and quarantined providers (`corruptStrikes >= Limits.MAX_CORRUPT_STRIKES`), computes clamped expected completion cost using `Hierarchy.tierSpec(m.tier).localityPenaltyMs`, and sorts ascending.

## Negative Logic (Prohibited Paths)

- Do NOT select an unauthorized or quarantined provider.

## Depth

DEPTH 0.88 (DEEP).

## Grill Log

- **Q:** Combine `failureRate` and `corruptStrikes` into `failure_risk`?
  **A:** Yes — penalizes flaky peers smoothly while immediately quarantining peers that hit `MAX_CORRUPT_STRIKES`.

## Referenced by

[[src/_MOC]] · [[decisions/ADR-0004-exchange-cost-scheduler]]
