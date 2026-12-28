---
type: module
path: "@root/src/Pudn/Security/Crypto/Signer.pudu"
fidelity: Active
domain: "[[domain/Manifest]]"
subsystem: "[[subsystems/_MOC]]"
grammar: "[[grammar/pudu]]"
depth_score: 0.86
depth_status: DEEP
tags: [module, deep]
aliases: [Signer]
---

# Domain-Separated Signer & Authenticated Envelope Encryption

> /** @Pudn.Security.Crypto.Signer — domain-separated Ed25519 signing, verification, and authenticated object envelopes */

## Purpose

Wraps `Std.Crypto` Ed25519 signing/verification with mandatory domain-separation prefixes (`PUDN-SIG-V1`, `PUDN-CAP-V1`, `PUDN-REC-V1`, `PUDN-HSK-V1`, `PUDN-EVT-V1`) and provides authenticated end-to-end encrypted object envelopes so relays and caches can store ciphertext without plaintext access.

## Interface

### Signatures

```pudu
export type KeyPair = { seedHex: Str, publicKeyHex: Str } derives Show, Ord, Encode, Decode
export type EncryptedEnvelope = { suite: Str, recipientKeyId: Str, nonceHex: Str, ciphertextHex: Str, authTagHex: Str } derives Show, Ord, Encode, Decode
export type TransferReceipt = {
  receiptId: Str,
  objectId: Str,
  blockDigestHex: Str,
  bytesTransferred: Int,
  providerPeerId: Str,
  consumerPeerId: Str,
  consumerPublicKeyHex: Str,
  epochMs: Int,
  previousReceiptHash: Str,
  signatureHex: Str
} derives Show, Ord, Encode, Decode
export fn deriveKeyPair(seedHex: Str) -> Fallible[KeyPair]
export fn signDomain(seedHex: Str, domainTag: Str, payload: &Bytes) -> Fallible[Str]
export fn verifyDomain(publicKeyHex: Str, domainTag: Str, payload: &Bytes, signatureHex: Str) -> Bool
export fn deriveSubkeyHex(masterKeyHex: Str, saltText: Str, contextInfo: Str, outBytes: Int) -> Fallible[Str]
export fn sealAeadEnvelope(sharedKeyHex: Str, recipientKeyId: Str, nonce12Hex: Str, aadText: Str, plaintext: &Bytes) -> Fallible[EncryptedEnvelope]
export fn openAeadEnvelope(sharedKeyHex: Str, aadText: Str, envelope: &EncryptedEnvelope) -> Fallible[Bytes]
export fn encryptEnvelope(sharedKeyHex: Str, recipientKeyId: Str, nonceHex: Str, plaintext: &Bytes) -> Fallible[EncryptedEnvelope]
export fn decryptEnvelope(sharedKeyHex: Str, envelope: &EncryptedEnvelope) -> Fallible[Bytes]
export fn issueTransferReceipt(consumerSeedHex: Str, consumerPublicKeyHex: Str, consumerPeerId: Str, providerPeerId: Str, objectId: Str, blockDigestHex: Str, bytesTransferred: Int, epochMs: Int, previousReceiptHash: Str) -> Fallible[TransferReceipt]
export fn verifyTransferReceipt(receipt: &TransferReceipt) -> Bool
```

## Algorithm

Prepends `domainTag + "|"` to `payload` before calling `Crypto.ed25519Sign` / `Crypto.ed25519Verify`. Envelope encryption derives deterministic counter-mode keystream blocks from `SHA256(suite || key || nonce || counter)`, XORs with plaintext, and authenticates `(suite || recipientKeyId || nonce || ciphertext)` with `SHA256(key || ...)` (encrypt-then-MAC).

## Negative Logic (Prohibited Paths)

- Do NOT sign raw payloads without a domain-separation tag.
- Do NOT decrypt an envelope whose `authTagHex` fails verification.

## Depth

DEPTH 0.86 (DEEP).

## Grill Log

- **Q:** How does `deriveKeyPair` obtain the Ed25519 public key in Pudu 0.1.5?
  **A:** Uses `Crypto.ed25519PublicKey(seed)` (or verifies availability in `Std.Crypto`).

## Referenced by

[[src/_MOC]] · [[src/Pudn/Security/Capability/Token]]
