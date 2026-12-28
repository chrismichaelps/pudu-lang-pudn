---
type: domain
tags: [domain]
aliases: [PudnFile, file.pudn]
---

# PudnFile (`file.pudn`)

- **Definition:** The standard portable PUDN descriptor file (`.pudn` extension) packaging a canonical signed [[domain/Manifest]], version header, optional origin/rendezvous hints, and integrity commitment.
- **Canonical invariant:** A `.pudn` file is never trusted until its format version, canonical schema, Merkle commitment, and optional publisher signature pass validation.
- **Portable form:** The SDK and native nodes read and write the same strict canonical JSON: single files and folders, at most 512 files and 65536 blocks, with an optional Ed25519 publisher signature. See [[src/Pudn/Object/PudnFile/Portable]].
- **Link form:** A `pudn://v1/` link pins the Merkle root (`root`) and the digest of the exact descriptor bytes (`meta`). See [[src/Pudn/Object/Link/ShareLink]].

## Referenced by

- [[domain/_MOC]]
- [[domain/Manifest]]
- [[decisions/ADR-0001-pudn-file-format]]
- [[src/Pudn/Object/PudnFile/Portable]]
- [[src/Pudn/Object/Link/ShareLink]]
