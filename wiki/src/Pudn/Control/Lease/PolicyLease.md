---
type: module
path: "@root/src/Pudn/Control/Lease/PolicyLease.pudu"
fidelity: Active
domain: "[[domain/Tenant]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.88
depth_status: DEEP
tags: [module, deep]
---

# Control-Plane Policy Leases & Degraded Mode

> /** @Pudn.Control.Lease.PolicyLease — cached authorization leases and fail-closed outage governance */

## Purpose

Decouples data-plane continuity from synchronous control-plane calls: allows existing authorized transfers to continue during a control-plane outage within cached lease validity, while failing closed for sensitive new access when leases expire.

## Interface

### Signatures

```pudu
export type PolicyLease = { tenantId: Str, issuedAtMs: Int, expiresAtMs: Int, graceUntilMs: Int, controlPlaneHealthy: Bool } derives Show, Ord, Encode, Decode
export fn issueLease(tenantId: Str, nowMs: Int, ttlMs: Int, graceMs: Int) -> PolicyLease
export fn markOutage(lease: &PolicyLease) -> PolicyLease
export fn authorize(lease: &PolicyLease, classification: DataClassification, isExistingTransfer: Bool, nowMs: Int) -> Fallible[Bool]
```

## Algorithm

1. If `nowMs < lease.expiresAtMs`, lease is valid -> `Ok(true)`.
2. If `!lease.controlPlaneHealthy` and `isExistingTransfer` and `nowMs < lease.graceUntilMs` and `!classificationSpec.failClosed`, allow graceful continuation -> `Ok(true)`.
3. Otherwise fail closed with `Error.Expired` (for expired leases) or `Error.PolicyDenied` (for sensitive new access during outage).

## Negative Logic (Prohibited Paths)

- Do NOT fail open for `Confidential` or `Restricted` new access during a control-plane outage.

## Depth

DEPTH 0.88 (DEEP).

## Grill Log

- **Q:** Allow existing non-sensitive transfers to finish during the grace window?
  **A:** Yes — balances resilience with strict fail-closed security for sensitive new access.

## Referenced by

[[src/_MOC]] · [[src/Pudn/Control/Plane/ControlPlane]]
