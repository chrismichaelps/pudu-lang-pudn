---
type: module
path: "@root/src/Pudn/Core/Validation/Rules.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
seam: "[[seams/Validation]]"
depth_score: 0.82
depth_status: DEEP
tags: [module, deep]
aliases: [Rules]
---

# Validation Rules

> /** @Pudn.Core.Validation.Rules — fluent composition of coded validation rules */

## Purpose

Provides `schema`, `check`, `holds`, `failures`, `enforce`, `isTrue`, and `isFalse` using `Callback.Mapper` so no inline arrow types appear in validation schemas.

## Interface

### Signatures

```pudu
export fn schema[T](rules: Array[Rule.Rule[T]]) -> Validator.Validator[T]
export fn check[T, V](name: Str, select: Mapper[T, V], predicate: Mapper[V, Bool], code: Str, message: Str) -> Rule.Rule[T]
export fn holds[T](validator: &Validator.Validator[T], subject: T) -> Bool
export fn failures[T](validator: &Validator.Validator[T], subject: T) -> Array[Str]
export fn enforce[T](validator: &Validator.Validator[T], subject: T) -> Fallible[T]
export fn isTrue(fact: Bool) -> Bool
export fn isFalse(fact: Bool) -> Bool
```

## Algorithm

Builds a `Validator.Validator[T]` by folding `Rule.Rule[T]` entries in order; executes via `Provider.run`.

## Negative Logic (Prohibited Paths)

- Do NOT call `Validator.validate` directly here; delegate to `Provider.run`.

## Depth

DEPTH 0.82 (DEEP).

## Grill Log

- **Q:** Should `check` accept `Mapper[T, V]` and `Mapper[V, Bool]`?
  **A:** Yes — matches `Callback.pudu` and `PuduLangValidator.Rule` cleanly without inline `fn(...)`.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
