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

CRITICAL — chains local process, LAN, workspace rendezvous, distributed directory, and origin fallback while isolating tenant records.

## Health

DRIFT 0 (HEALTHY). Signed expiring records prevent stale or poisoned provider entries.

## Referenced by

- [[seams/_MOC]]
- [[domain/Peer]]
