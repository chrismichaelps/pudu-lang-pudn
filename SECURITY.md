# Security Policy — PUDN (`@pudu-lang-pudn/core`)

## Reporting a vulnerability

Report security vulnerabilities privately through GitHub Security Advisories for this repository (open the **Security** tab and choose **Report a vulnerability**), or contact the maintainer privately at <chrisperezsantiago1@gmail.com>. Do not open a public issue for an unpatched vulnerability. Expect an initial acknowledgment within 7 days.

## Security and trust boundaries

PUDN treats all network peers, relays, origins, wire frames, `.pudn` descriptors, manifests, compressed blocks, and foreign-function inputs as untrusted until cryptographically verified:

- **Zero unverified exposure:** Every block must pass SHA-256 digest and Merkle-root verification before entering durable storage or being returned to callers.
- **Domain-separated cryptography:** Signatures, Merkle nodes, handshakes, capabilities, discovery records, feed events, and transfer receipts use distinct canonical domain prefixes to prevent cross-protocol replay or confusion.
- **Constant-time authentication:** ChaCha20-Poly1305 AEAD and tag checks verify authenticity in constant time before decrypting or exposing plaintext; failed checks zero output lengths.
- **Bounded memory and bomb guards:** Wire frames (`8 MiB`), manifests (`2 MiB`), blocks (`4 MiB`), Merkle proofs (`64` steps), C11 staging arenas (`16 MiB`), and LZ77 decompression (`maxOutputBytes`) enforce hard pre-allocation limits.
- **Tenant isolation and fail-closed outages:** Caches, discovery records, handshakes, and leases enforce strict `tenantId` boundaries; new `Confidential` and `Restricted` grants fail closed when a control plane is unreachable.

The player's wire handshake is bound to the link. Each hello carries an X25519 key and an HMAC-SHA256 proof keyed by SHA-256 of `PUDN-LINK-V1|` and the root, so a party that carries the bytes but lacks the link cannot pose as a peer, read the session, or change its capability bits. The handshake does not identify a person or a device: anyone who holds the link passes the check and can pose as a peer to others who hold it. After the handshake a session serves only the object whose link was proven, and it answers requests for any other object as not held.

## In scope

- Forging or bypassing SHA-256, Merkle, Ed25519, HMAC-SHA256, HKDF-SHA256, or ChaCha20-Poly1305 verification.
- Cross-tenant data, cache, or discovery leakage, or capability/lease privilege escalation.
- Replay, downgrade, version-rollback, or unknown-critical-extension bypasses in handshakes, manifests, or causal feeds.
- Out-of-bounds memory access, integer overflow, stack exhaustion, or decompression bombs in `native/pudn_accel/`.
- Silent exposure of unverified or corrupted bytes during progressive streaming or Reed-Solomon reconstruction.

## Out of scope

- Volumetric network flooding against a public node configured without rate limits or quotas.
- Plaintext copies already legitimately decrypted and exported outside PUDN's control by an authorized recipient.
- Cryptographic compromise caused by a caller leaking its own Ed25519 seed or symmetric key outside PUDN.
