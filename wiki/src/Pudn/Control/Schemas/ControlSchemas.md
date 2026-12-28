---
type: module
path: "@root/src/Pudn/Control/Schemas/ControlSchemas.pudu"
fidelity: Active
domain: "[[seams/Validation]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Control Plane Validation Schemas

> /** @Pudn.Control.Schemas.ControlSchemas — fluent validation schemas for resource budgets */

## Purpose

Validates `ResourceBudget` bounds via `Pudn.Core.Validation.Rules`.

## Interface

### Signatures

```pudu
export fn budgetSchema() -> Validator.Validator[ResourceBudget]
export fn enforceBudget(budget: &ResourceBudget) -> Fallible[ResourceBudget]
```

## Algorithm

Checks all five budget dimensions are strictly positive.

## Negative Logic (Prohibited Paths)

- Do NOT accept zero or negative budgets.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Keep budget schema in `Schemas` tier?
  **A:** Yes.

## Referenced by

[[src/_MOC]] · [[seams/Validation]]
