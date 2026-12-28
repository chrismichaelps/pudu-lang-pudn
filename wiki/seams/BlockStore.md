---
type: seam
capacity: BACKBONE
capacity_score: 9
lifecycle: BACKBONE
drift_score: 0
drift_status: HEALTHY
production_adapters: 2
change_freq_per_quarter: 3
tags: [seam, backbone]
---

# BlockStore (seam)

## Classification

BACKBONE — separates block persistence (in-memory, filesystem) from verification decorators, tenant-scoped caching, and replication policy.

## Health

DRIFT 0 (HEALTHY). Verifying decorator prevents unverified bytes from ever being persisted or served.

## Referenced by

- [[seams/_MOC]]
- [[domain/Block]]
