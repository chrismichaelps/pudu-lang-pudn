---
type: module
path: "@root/src/Pudn/Exchange/Schemas/ExchangeSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Exchange Validation Schemas

> /** @Pudn.Exchange.Schemas.ExchangeSchemas — fluent validation schemas for exchange options */

## Purpose

Validates `ExchangeOptions` concurrency and fairness bounds via `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn exchangeOptionsSchema() -> Validator.Validator[ExchangeOptions]
export fn enforceExchangeOptions(options: &ExchangeOptions) -> Fallible[ExchangeOptions]
```

## Algorithm

Checks `maxConcurrentRequests` in `[1, Limits.MAX_CONCURRENT_REQUESTS]` and `maxPerPeerInFlight` in `[1, maxConcurrentRequests]`.

## Negative Logic (Prohibited Paths)

- Do NOT allow unbounded concurrent request windows.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Enforce `maxPerPeerInFlight <= maxConcurrentRequests`?
  **A:** Yes — prevents misconfigured fairness bounds.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
