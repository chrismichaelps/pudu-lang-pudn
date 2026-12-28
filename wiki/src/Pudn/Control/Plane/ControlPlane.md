---
type: module
path: "@root/src/Pudn/Control/Plane/ControlPlane.pudu"
fidelity: Active
domain: "[[domain/Tenant]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
---

# Multi-Tenant Control Plane

> /** @Pudn.Control.Plane.ControlPlane — tenant registration, policy leases, quotas, and administrative audit log */

## Purpose

Coordinates multi-tenant policies, resource budgets, policy leases, and immutable audit trails cleanly separated from data-plane block transfers.

## Interface

### Signatures

```pudu
export type ControlPlaneState = { profile: OperatingProfile, policies: Map[Str, TenantPolicy], budgets: Map[Str, ResourceBudget], leases: Map[Str, PolicyLease], auditLog: Array[AuditEntry] }
export fn create(profile: OperatingProfile) -> ControlPlaneState
export fn registerTenant(plane: &ControlPlaneState, policy: TenantPolicy, budget: ResourceBudget, nowMs: Int) -> ControlPlaneState
export fn authorizeAccess(plane: &ControlPlaneState, ctx: &PolicyContext, isExistingTransfer: Bool) -> Threaded[ControlPlaneState, PolicyDecision]
```

## Algorithm

Looks up tenant policy and lease, verifies lease validity (`PolicyLease.authorize`), runs RBAC/ABAC `Engine.evaluate`, and appends the resulting `AuditEntry` to `auditLog`.

## Negative Logic (Prohibited Paths)

- Do NOT allow unregistered tenants to access resources under `ManagedHybrid` or `PrivateEnterprise` profiles.

## Depth

DEPTH 0.86 (DEEP).

## Grill Log

- **Q:** Append denied decisions to `auditLog`?
  **A:** Yes — `decide` records audit entries for compliance visibility while `authorizeAccess` enforces refusal.

## Referenced by

[[src/_MOC]] · [[domain/Tenant]]
