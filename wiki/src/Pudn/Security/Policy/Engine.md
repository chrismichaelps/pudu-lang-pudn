---
type: module
path: "@root/src/Pudn/Security/Policy/Engine.pudu"
fidelity: Active
domain: "[[domain/Tenant]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
seam: "[[seams/PolicyEngine]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
aliases: [PolicyEngineModule]
---

# RBAC/ABAC Enterprise Policy Engine

> /** @Pudn.Security.Policy.Engine — RBAC/ABAC authorization, tenant isolation, region/device rules, and audit trail */

## Purpose

Evaluates contextual enterprise authorization requests (`PolicyContext`) against `TenantPolicy` (allowed regions, managed-device requirement for Confidential/Restricted objects, bandwidth caps, allowed roles, and publisher trust) and emits immutable `AuditEntry` records.

## Interface

### Signatures

```pudu
export type PolicyContext = { tenantId: Str, subjectId: Str, targetTenantId: Str, region: Str, deviceManaged: Bool, classification: DataClassification, requestedAction: CapabilityAction, nowMs: Int } derives Show, Ord, Encode, Decode
export type TenantPolicy = { tenantId: Str, allowedRegions: Array[Str], requireManagedDeviceForSensitive: Bool, maxBandwidthBps: Int, retentionTtlMs: Int } derives Show, Ord, Encode, Decode
export type PolicyDecision = { allowed: Bool, reason: Str, audit: AuditEntry } derives Show, Ord, Encode, Decode
export type AuditEntry = { tenantId: Str, subjectId: Str, action: Str, allowed: Bool, reason: Str, timestampMs: Int } derives Show, Ord, Encode, Decode
export fn evaluate(policy: &TenantPolicy, ctx: &PolicyContext) -> Fallible[PolicyDecision]
```

## Algorithm

1. Enforces `ctx.tenantId == policy.tenantId` and `ctx.targetTenantId == policy.tenantId` (else `Error.TenantIsolation`).
2. Enforces region allowlist when non-empty (else `Error.PolicyDenied`).
3. Uses `Profile.classificationSpec(ctx.classification).failClosed` to require `ctx.deviceManaged` when `policy.requireManagedDeviceForSensitive` is enabled.
4. Returns `PolicyDecision` with structured `AuditEntry`.

## Negative Logic (Prohibited Paths)

- Do NOT leak another tenant's existence or policy details on cross-tenant denial.

## Depth

DEPTH 0.86 (DEEP).

## Grill Log

- **Q:** Should `evaluate` return `Err(PolicyDenied)` or `Ok(PolicyDecision{allowed: false})`?
  **A:** Return `Err(TenantIsolation)` / `Err(PolicyDenied)` for strict boundary enforcement, and provide `decide` returning `PolicyDecision` with audit log for callers recording audit trails.

## Referenced by

[[src/_MOC]] · [[seams/PolicyEngine]]
