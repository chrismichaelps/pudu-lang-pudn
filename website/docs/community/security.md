---
title: "Security"
description: "How to report a vulnerability in PUDN privately, and which kinds of problem the project treats as in scope."
---

# Security

A vulnerability in PUDN must be reported privately, and it must not be placed in a public issue. The repository's Security tab offers the private route. Open [github.com/chrismichaelps/pudu-lang-pudn](https://github.com/chrismichaelps/pudu-lang-pudn), choose the Security tab, and select **Report a vulnerability**. The full policy, which also names the expected first response, is in [SECURITY.md](https://github.com/chrismichaelps/pudu-lang-pudn/blob/dev/SECURITY.md).

The policy treats every network peer, relay, wire frame, descriptor, and foreign-function input as untrusted until it has been verified. Problems that defeat that verification are in scope. These include forging or bypassing the hash, Merkle, signature, or authenticated encryption checks, leaking data between tenants or from one cache to another, and replaying or downgrading a handshake or manifest. Memory faults, integer overflows, and decompression bombs in the native code are also in scope, as is any path through which unverified or corrupted bytes reach a reader during streaming.

Out of scope are volumetric flooding against a public node that has no rate limits, plaintext that an authorized recipient has already decrypted and exported, and cryptographic compromise caused by a caller who leaks its own key material. A report should describe the input that triggers the problem and the observed effect, so that it can be reproduced.
