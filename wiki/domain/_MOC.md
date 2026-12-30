---
type: domain
tags: [domain, moc]
aliases: [Domain MOC, Glossary]
---

# Domain Glossary

Canonical PUDN domain vocabulary. Every module, seam, and type maps directly to a concept defined here.

| Concept | Definition |
| --- | --- |
| [[domain/Object]] | Logical data unit identified by a domain-separated, versioned identifier across 6 categories. |
| [[domain/Manifest]] | Canonical metadata committing to block layout, Merkle root, seek maps, lineage, and publisher signature. |
| [[domain/PudnFile]] | Standard `.pudn` (`file.pudn`) portable descriptor file carrying a verified manifest and retrieval hints. |
| [[domain/Block]] | Bounded, independently verifiable transfer unit with explicit 6-state lifecycle. |
| [[domain/Peer]] | Network participant fulfilling policy-driven roles (consumer, producer, cache, replica, relay, gateway, discovery, management). |
| [[domain/Exchange]] | Adaptive multi-source scheduler and retrieval engine optimizing expected completion cost under policy and fairness constraints. |
| [[domain/Stream]] | Verified progressive range reader with bounded lookahead, consumer backpressure, and seek reprioritization. |
| [[domain/Feed]] | Signed, causally ordered append-only event stream and immutable revision history with gap repair. |
| [[domain/Tenant]] | Multi-tenant security domain isolating discovery, caches, authorization capabilities, quotas, and audit trails. |
| [[domain/Drop]] | One invitation or one call to send: a meeting place, guests, and bounded lists of items. |
| [[domain/Contact]] | A person met before by sending, with a name, a trusted flag, and a standing place. |

## Referenced by

- [[00-INDEX]]
- [[architecture/_MOC]]
