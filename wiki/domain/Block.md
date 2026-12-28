---
type: domain
tags: [domain]
aliases: [Block, BlockState]
---

# Block

- **Definition:** A bounded unit of transferable and cryptographically verifiable payload data.
- **Lifecycle:** `Unknown → Requested → Received → Verified → Persisted → Evicted`.
- **Canonical invariant:** Bytes are never exposed to consumers as readable or complete until verified against their expected digest and Merkle commitment.

## Referenced by

- [[domain/_MOC]]
- [[domain/Exchange]]
- [[domain/Stream]]
