---
type: module
path: "@root/src/Pudn/Core/Validation/Predicates.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
aliases: [Predicates]
---

# Validation Predicates

> /** @Pudn.Core.Validation.Predicates — reusable atomic predicates for schemas */

## Purpose

Exports pure predicates (`isNonEmptyText`, `isWithin`, `isPositive`, `isNonNegative`, `isHexOfLength`, `hasPudnExtension`) composed by unit schemas.

## Interface

### Signatures

```pudu
export fn isNonEmptyText(text: Str) -> Bool
export fn isWithin(value: Int, low: Int, high: Int) -> Bool
export fn isPositive(value: Int) -> Bool
export fn isNonNegative(value: Int) -> Bool
export fn isHexOfLength(text: Str, expectedLength: Int) -> Bool
export fn hasPudnExtension(path: Str) -> Bool
```

## Algorithm

Pure boolean checks using `Limits.PUDN_FILE_EXTENSION` and hex character validation.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode `".pudn"` or `64` inside predicates; use `Limits`.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Should `hasPudnExtension` reject bare `".pudn"` with no basename?
  **A:** Yes — trimmed length must strictly exceed `Limits.PUDN_FILE_EXTENSION.length()`.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
