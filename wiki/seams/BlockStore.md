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

BACKBONE — separates block persistence (the in-memory `BlockStore` in `Storage/Store/BlockStore.pudu`, and `saveBlockFile` and `loadBlockFile` for files) from verified access (`putVerified` and `getVerified`, which check the digest), tenant-scoped keys (`partitionKey`), and the replication policy in `Storage/Policy`.

## Health

DRIFT 0 (HEALTHY). `putVerified` verifies a block before it is stored, and `getVerified` returns only a block in a readable verified state.

## Referenced by

- [[seams/_MOC]]
- [[domain/Block]]
