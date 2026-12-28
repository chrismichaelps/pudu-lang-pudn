---
type: module
path: "@root/src/Pudn/Control/Tenant/Quota.pudu"
fidelity: Active
domain: "[[domain/Tenant]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.82
depth_status: DEEP
tags: [module, deep]
---

# Resource Budgets & Tenant Quotas

> /** @Pudn.Control.Tenant.Quota — bounded memory, disk, connection, and bandwidth governance */

## Purpose

Enforces configured resource budgets (`maxConnections`, `maxInFlightRequests`, `maxMemoryBytes`, `maxDiskBytes`, `maxBandwidthBps`) per node and per tenant.

## Interface

### Signatures

```pudu
export type ResourceBudget = { maxConnections: Int, maxInFlightRequests: Int, maxMemoryBytes: Int, maxDiskBytes: Int, maxBandwidthBps: Int } derives Show, Ord, Encode, Decode
export type ResourceUsage = { activeConnections: Int, inFlightRequests: Int, memoryBytes: Int, diskBytes: Int, bandwidthBps: Int } derives Show, Ord, Encode, Decode
export fn defaultBudget() -> ResourceBudget
export fn checkUsage(budget: &ResourceBudget, usage: &ResourceUsage) -> Fallible[Bool]
```

## Algorithm

Checks every dimension of `usage` against `budget`, refusing any overrun with `Error.ResourceExhausted`.

## Negative Logic (Prohibited Paths)

- Do NOT permit unbounded connections, buffers, or disk growth.

## Depth

DEPTH 0.82 (DEEP).

## Grill Log

- **Q:** Return `ResourceExhausted` naming the exact exceeded dimension?
  **A:** Yes — aids operations diagnostics immediately.

## Referenced by

[[src/_MOC]] · [[domain/Tenant]]
