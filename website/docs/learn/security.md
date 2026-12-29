---
title: "Security"
description: "What PUDN protects and what it leaves to the user, how a link is checked, the bounds that apply, and how to report a vulnerability."
level: "background"
---

# Security

This page states what PUDN protects and what it does not. PUDN has not been independently audited, and the claims below describe the design and its tests, not an external review.

Content is protected by verification. Every block is checked by SHA-256 against a Merkle root that is part of the link, and a block that fails the check is never used. A descriptor is checked against the `meta` digest of the link, and a signed descriptor is also checked against its signature. Traffic between two sessions is protected by keys from an X25519 exchange, authenticated with a value derived from the root in the link, so a computer in the middle that lacks the link can neither read nor change it. A peer that does not know the link receives no answer, so a stranger cannot even confirm that the object exists.

Several protections are not provided. Anyone who holds a link can download the object, so the link functions as a key and should be shared only with people who should have the file. Peers are not identity-checked, and the design checks content only. Downloaded files are saved as ordinary files on disk, and PUDN does not encrypt those copies. A relay learns which addresses connect and when, and a local network observer sees the announcements, which carry only a hash. A shared link works only while its session is open, which limits availability but is also a form of control over the object.

The engine enforces fixed bounds on what it accepts. A descriptor may hold at most 512 files and 65536 blocks, and the link parser ignores malformed peer and relay entries. A link may name a web server that keeps the files. The engine refuses such a server when it is on this machine or on a private network, unless the session is local only. The JavaScript peer in Node dials a web address only when it is public, unless `nearby` is set, and it ignores addresses told by a peer that lie in a narrower network than that peer, or that arrive through a relay. HTTPS certificates are checked by the system TLS library. Every block and the descriptor from a web server are checked against the link in the same way as blocks from a peer.

The desktop app opens a finished file only when it is media or a document, and it never opens programs or scripts received from others.

PUDN has not been tried between separate home networks by people outside the project, and it has not been reviewed by an outside security firm. The current code should be treated as early software, and the risks described above should be weighed before any sensitive file is shared.

Vulnerabilities should be reported privately, not in a public issue. The repository's Security tab at [github.com/chrismichaelps/pudu-lang-pudn](https://github.com/chrismichaelps/pudu-lang-pudn) offers the report route, and the full policy is in [SECURITY.md](https://github.com/chrismichaelps/pudu-lang-pudn/blob/dev/SECURITY.md). The community page repeats that route in [Community security](../community/security.md).
