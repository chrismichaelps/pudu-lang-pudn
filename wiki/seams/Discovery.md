---
type: seam
capacity: CRITICAL
capacity_score: 8
lifecycle: CRITICAL
drift_score: 0
drift_status: HEALTHY
production_adapters: 2
change_freq_per_quarter: 2
tags: [seam, critical]
---

# Discovery (seam)

## Classification

CRITICAL — chains the stages `LocalProcess`, `LanDiscovery`, `WorkspaceRendezvous`, `DistributedDirectory`, and `OriginFallback` in `Discovery/Pipeline/Resolver.pudu`, over a tenant-scoped `DiscoveryDirectory`.

## Health

DRIFT 0 (HEALTHY). Signed expiring records prevent stale or poisoned provider entries.

## Referenced by

- [[seams/_MOC]]
- [[domain/Peer]]
