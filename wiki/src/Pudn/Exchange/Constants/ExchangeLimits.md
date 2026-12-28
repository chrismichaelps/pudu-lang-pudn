---
type: module
path: "@root/src/Pudn/Exchange/Constants/ExchangeLimits.pudu"
fidelity: Active
domain: "[[domain/Exchange]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Exchange Limits

> /** @Pudn.Exchange.Constants.ExchangeLimits — provider scoring weights, window bounds, and exchange validation codes */

## Purpose

Defines scoring weights (`MIN_THROUGHPUT_BPS`, `LATENCY_WEIGHT`, `QUEUE_STEP_MS`, `FAILURE_PENALTY_MS`, `CORRUPT_STRIKE_PENALTY_MS`, `POLICY_COST_WEIGHT`), fairness limits, and `PUDN7xxx` validation codes.

## Interface

### Signatures

```pudu
export const MIN_THROUGHPUT_BPS: Float64
export const LATENCY_WEIGHT: Float64
export const QUEUE_STEP_MS: Float64
export const FAILURE_PENALTY_MS: Float64
export const CORRUPT_STRIKE_PENALTY_MS: Float64
export const POLICY_COST_WEIGHT: Float64
export const DEFAULT_MAX_PER_PEER_INFLIGHT: Int
export const CODE_BAD_WINDOW: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode scoring multipliers inside `ProviderScore.pudu`.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Floor `throughputBps` at `MIN_THROUGHPUT_BPS = 65536.0` (64 Kbps) to avoid division-by-zero or infinity spikes?
  **A:** Yes — ensures finite, deterministic cost ordering for every candidate provider.

## Referenced by

[[src/_MOC]] · [[domain/Exchange]]
