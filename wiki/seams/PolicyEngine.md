---
type: seam
capacity: CRITICAL
capacity_score: 8
lifecycle: CRITICAL
drift_score: 0
drift_status: HEALTHY
production_adapters: 1
change_freq_per_quarter: 2
tags: [seam, critical]
---

# PolicyEngine (seam)

## Classification

CRITICAL — enforces RBAC/ABAC, tenant isolation, capability scope, and fail-closed lease expiration (`Security/Policy/Engine.pudu`, `Control/Lease/PolicyLease.pudu`) across data-plane and control-plane operations.

## Health

DRIFT 0 (HEALTHY).

## Referenced by

- [[seams/_MOC]]
- [[domain/Tenant]]
