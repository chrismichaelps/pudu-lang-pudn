---
type: architecture
tags: [architecture]
aliases: [Language, Architecture Vocabulary]
---

# Canonical Architecture Vocabulary

- **Module:** Any Pudu file or C translation unit exposing an interface over a hidden implementation.
- **Interface:** Everything a caller must know: exported types, signatures, invariants, error kinds, and ordering constraints.
- **Depth:** Ratio of hidden algorithmic/protocol complexity to the surface area a caller must learn.
- **Seam:** An explicit architectural boundary separating a contract from pluggable strategies or adapters (`BACKBONE`, `CRITICAL`, `EXPLORATORY`, `INTERNAL`).
- **Tier:** A strictly ordered subfolder inside a unit; a module may only import from its own tier or a lower tier.

## Referenced by

- [[architecture/_MOC]]
- [[00-INDEX]]
