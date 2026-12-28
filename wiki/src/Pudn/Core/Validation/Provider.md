---
type: module
path: "@root/src/Pudn/Core/Validation/Provider.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
seam: "[[seams/Validation]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
aliases: [Provider, HasValidator]
---

# Validation Provider (Generic Fluent Validation Root)

> /** @Pudn.Core.Validation.Provider — generic trait-keyed fluent validation root */

## Purpose

Defines `HasValidator` and the generic runtime validation path (`validate`, `validateOk`, `isValid`, `failures`, `enforce`, `validateAll`, `enforceAll`, `run`) plus `FieldErrors` and `FieldResults` templates. `Validator.validate` is called exclusively in this module.

## Interface

### Signatures

```pudu
export template FieldErrors[T] { FormErrors[T] }
export template FieldResults[T, E = Str] { ResultFields[T, E] }
export trait HasValidator { fn validator(self: &Self) -> Validator.Validator[Self] }
export fn validate[T: HasValidator](value: &T) -> Validation.ValidationResult
export fn validateOk[T: HasValidator](value: &T) -> Result[T, Validation.ValidationResult]
export fn isValid[T: HasValidator](value: &T) -> Bool
export fn failures[T: HasValidator](value: &T) -> Array[Str]
export fn enforce[T: HasValidator](value: &T) -> Fallible[T]
export fn validateAll[T: HasValidator](values: &Array[T]) -> Array[Validation.ValidationResult]
export fn enforceAll[T: HasValidator](values: &Array[T]) -> Fallible[Array[T]]
export fn run[T](validator: &Validator.Validator[T], value: T) -> Validation.ValidationResult
```

## Algorithm

Delegates every `HasValidator` check through `Validator.validate(&value.validator(), *value)` and converts failures into `Error.InvalidArgument`.

## Negative Logic (Prohibited Paths)

- Do NOT call `Validator.validate` outside this module.
- Do NOT supply fallback defaults for invalid values; always refuse.

## Depth

DEPTH 0.86 (DEEP). Single generic root for every domain schema and test suite.

## Grill Log

- **Q:** Should `enforce` return all broken rules or only the first?
  **A:** All broken rules joined by `"; "` so callers see every violation in one round-trip.

## Referenced by

[[src/_MOC]] · [[seams/Validation]] · [[decisions/ADR-0003-fluent-validation-root]]
