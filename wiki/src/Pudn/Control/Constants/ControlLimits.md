---
type: module
path: "@root/src/Pudn/Control/Constants/ControlLimits.pudu"
fidelity: Active
domain: "[[domain/Tenant]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.78
depth_status: DEEP
tags: [module, deep]
---

# Control Plane Limits

> /** @Pudn.Control.Constants.ControlLimits — default resource budgets and control validation codes */

## Purpose

Defines default connection, memory, disk, and bandwidth budgets and control validation codes.

## Interface

### Signatures

```pudu
export const DEFAULT_MAX_CONNECTIONS: Int
export const DEFAULT_MAX_MEMORY_BYTES: Int
export const DEFAULT_MAX_DISK_BYTES: Int
export const DEFAULT_MAX_BANDWIDTH_BPS: Int
export const CODE_BAD_BUDGET: Str
```

## Algorithm

Pure `export const` declarations.

## Negative Logic (Prohibited Paths)

- Do NOT hardcode quota bounds in `Quota.pudu`.

## Depth

DEPTH 0.78 (DEEP).

## Grill Log

- **Q:** Require all 4 budget dimensions to be strictly positive?
  **A:** Yes — bounded resource use is a core PUDN design principle.

## Referenced by

[[src/_MOC]] · [[domain/Tenant]]
