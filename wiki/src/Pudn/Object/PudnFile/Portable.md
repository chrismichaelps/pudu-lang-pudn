---
type: module
path: "@root/src/Pudn/Object/PudnFile/Portable.pudu"
tags: [module, pudn-file]
---

# Portable `.pudn` Descriptor

> /** @Pudn.Object.PudnFile.Portable — portable multi-file .pudn descriptor shared byte-for-byte with native nodes */

## Purpose

Describes one file or a whole folder: block layout, Merkle root, file table, and an optional Ed25519 publisher signature. The native reader opens the same envelope. A `.pudn` file is strict canonical JSON.

## Limits

- Single files and folders: at most 512 files (`MAX_BUNDLE_FILES`) and 65536 blocks.
- Block size is chosen from the total size, between 16 KiB and 4 MiB (`autoBlockSize` in `packages/sdk/js/src/format/descriptor/blocks.js`).
- Encoded size is capped at `MAX_MANIFEST_BYTES`.

## Interface

### Types

```pudu
export type PortableFile = { index: Int, path: Str, offset: Int, length: Int, kind: Str, mimeType: Str, container: Str }
export type PortableDescriptor = {
  formatVersion: Int,
  protocolVersion: Int,
  objectId: Str,
  merkleRoot: Str,
  name: Str,
  totalSize: Int,
  blockSize: Int,
  blockCount: Int,
  files: Array[PortableFile],
  publisherKeyHex: Option[Str],
  signatureHex: Option[Str],
  blocks: Array[BlockEntry]
}
```

### Signatures

```pudu
export fn build(name: Str, files: Array[PortableFile], payload: &Bytes, blockSize: Int) -> Fallible[PortableDescriptor]
export fn sign(seedHex: Str, descriptor: &PortableDescriptor) -> Fallible[PortableDescriptor]
export fn encodeText(descriptor: &PortableDescriptor) -> Fallible[Str]
export fn decodeText(text: Str) -> Fallible[PortableDescriptor]
export fn verify(descriptor: &PortableDescriptor) -> Fallible[()]
```

## Algorithm

- `build` chunks the joined file bytes into fixed blocks, computes the Merkle root and object ID, and verifies the result.
- `sign` signs the name, sizes, block size, Merkle root, and the complete file table with the publisher seed. Length prefixes keep two descriptors from sharing one signed message.
- `encodeText` writes canonical text. An unsigned descriptor leaves the signature members out instead of writing `null`.
- `decodeText` checks the size cap, parses, and calls `verify`.
- `verify` checks versions, the contiguous block layout, the Merkle root, the object ID, the file table (no duplicate paths, no path that is also a folder, files covering the object exactly), and any signature.

## Negative Logic (Prohibited Paths)

- Do NOT trust a valid signature as an identity decision. It proves who published the descriptor; trusting that key is the caller's choice.
- Do NOT accept a descriptor whose name contains `/`.

## Referenced by

- [[src/_MOC]]
- [[domain/PudnFile]]
- [[src/Pudn/Object/Link/ShareLink]]
- [[src/PudnSdk]]
