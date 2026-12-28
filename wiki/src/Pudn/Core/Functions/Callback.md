---
type: module
path: "@root/src/Pudn/Core/Functions/Callback.pudu"
fidelity: Active
domain: "[[domain/Exchange]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.85
depth_status: DEEP
tags: [module, deep]
aliases: [Callback]
---

# Callback

> /** @Pudn.Core.Functions.Callback — shared named function aliases across the entire codebase */

## Purpose

Eliminates inline `fn(...) -> ...` signatures everywhere in PUDN by defining canonical role-named function type aliases (`Callback`, `CallbackOf`, `Callback2`, `Thunk`, `Transform`, `Combine`, `Mapper`, `BiMapper`, `Reducer`, `Equality`, `Comparator`, `Pairwise`, `Predicate`, `Projection`, `KeyOf`, `Gate`, `TryThunk`, `TryMapper`, `TryBiMapper`, `TryTransform`, `TryProjection`, `TryPredicate`, `OptMapper`, `OptProjection`, `Opener`, `CostScorer`, `PolicyGuard`, `EventSink`).

## Interface

### Signatures

```pudu
export type Callback = fn() -> ()
export type CallbackOf[A] = fn(A) -> ()
export type Callback2[A, B] = fn(A, B) -> ()
export type Thunk[T] = fn() -> T
export type Transform[T] = fn(T) -> T
export type Combine[T] = fn(T, T) -> T
export type Mapper[I, O] = fn(I) -> O
export type BiMapper[A, B, O] = fn(A, B) -> O
export type Reducer[Acc, T] = fn(Acc, T) -> Acc
export type Equality[T] = fn(&T, &T) -> Bool
export type Comparator[T] = fn(&T, &T) -> Int
export type Pairwise[T, R] = fn(&T, &T) -> R
export type Predicate[T] = fn(&T) -> Bool
export type Projection[S, R] = fn(&S) -> R
export type KeyOf[T] = fn(&T) -> Str
export type Gate[T] = Mapper[T, Bool]
export type TryThunk[T, E] = fn() -> Result[T, E]
export type TryMapper[I, O, E] = fn(I) -> Result[O, E]
export type TryBiMapper[A, B, O, E] = fn(A, B) -> Result[O, E]
export type TryTransform[T, E] = fn(T) -> Result[T, E]
export type TryProjection[S, R, E] = fn(&S) -> Result[R, E]
export type TryPredicate[T, E] = fn(&T) -> Result[Bool, E]
export type OptMapper[I, O] = fn(I) -> Option[O]
export type OptProjection[S, R] = fn(&S) -> Option[R]
export type Opener = Thunk[Callback]
export type CostScorer[T] = Projection[T, Float64]
export type PolicyGuard[Ctx, Res] = fn(&Ctx, &Res) -> Bool
export type EventSink[E] = CallbackOf[E]
```

### Linkage

- **Requires:** none
- **Consumed by:** all units across layers 0–9

## Algorithm

Pure type alias declarations with `@since("0.1.0")`.

## Negative Logic (Prohibited Paths)

- Do NOT place runtime logic in this module.
- Do NOT write inline `fn(...)` types anywhere else in the codebase.

## Depth

DEPTH 0.85 (DEEP). Single canonical vocabulary for all higher-order contracts.

## Grill Log

- **Q:** Should PUDN-specific aliases (`CostScorer`, `PolicyGuard`, `EventSink`) live here or in a separate file?
  **A:** Keep core reusable aliases here so every layer can import from one canonical tier without upward coupling. _Rejected:_ scattering arrow aliases across upper units.

## Referenced by

[[src/_MOC]] · [[grammar/pudu]]
