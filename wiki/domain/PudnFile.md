---
type: domain
tags: [domain]
aliases: [PudnFile, file.pudn]
---

# PudnFile (`file.pudn`)

- **Definition:** The standard portable PUDN descriptor file (`.pudn` extension) packaging a canonical signed [[domain/Manifest]], version header, optional origin/rendezvous hints, and integrity commitment.
- **Canonical invariant:** A `.pudn` file is never trusted until its format version, canonical schema, Merkle commitment, and optional publisher signature pass validation.

## Referenced by

- [[domain/_MOC]]
- [[domain/Manifest]]
- [[decisions/ADR-0001-pudn-file-format]]
