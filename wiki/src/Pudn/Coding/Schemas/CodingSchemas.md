---
type: module
path: "@root/src/Pudn/Coding/Schemas/CodingSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Coding Validation Schemas

> /** @Pudn.Coding.Schemas.CodingSchemas — fluent validation schemas for erasure coding options */

## Purpose

Validates `CodingOptions` stripe bounds via `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn codingOptionsSchema() -> Validator.Validator[CodingOptions]
export fn enforceCodingOptions(options: &CodingOptions) -> Fallible[CodingOptions]
```

## Algorithm

Checks `stripeSize` in `[MIN_STRIPE_BLOCKS, MAX_STRIPE_BLOCKS]`.

## Negative Logic (Prohibited Paths)

- Do NOT accept stripe sizes below 2.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Keep coding optional and disabled unless explicitly requested?
  **A:** Yes — matches spec Section 7 guidance that coding is optional and benchmark-driven.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
