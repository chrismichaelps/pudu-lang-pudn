---
type: handoff
date: 2026-12-31
status: DONE
tags: [handoff]
---

# Handoff — Laboratory signatures (2026-12-31)

## Done

- The decided design of laboratory signatures is recorded on [[src/PudnLab]].
- The code does this now. The laboratory checks Ed25519 itself. It does not link PUDN code. SHA-512 and Ed25519 verification are in `packages/lab/src/crypto/`.
- A signed descriptor is accepted only when its publisher signature fits the signed text in `packages/conformance/SPECIFICATION.md`: `PUDN-SIG-V1`, `portable-v1`, name, size, block, root, files, publisher key. Text fields are length-prefixed.
- The published signed descriptor `a folder, signed` is accepted. `a signature over another name` and `a signature over another type` are refused. A key without a signature is still refused.
- A channel notice is accepted only when its signature fits the channel key. The signed bytes are `PUDN-NOTICE-V1|` followed by the notice body. A signature whose S is not below the order of the group is refused.
- The laboratory takes a channel notice only when its layout, its rules, and its signature fit. The remaining notice rules are judged now.
- The layout is the one in `packages/conformance/SPECIFICATION.md`: kind, key, number, issued, expires, root, meta, bytes, files, object name of at most 255 bytes, channel name of at most 64 bytes, signature of 64 bytes. Numbers go up to 2^53-1. Text is UTF-8 without a zero byte. The key is not all zeros.
- Kind 1 names and describes an object, must expire after it was issued, and may last at most 366 days. Kind 2 names an object that was taken back and nothing else. Kind 3 ends the channel and names no object. A withdrawn or ended notice has no expiry, no meta, no size, no files, and no object name.
- The published vectors were checked: 110 fit, 0 wrong, 0 open. The 14 published bad notices that were open before are refused now: a kind nobody knows; number 0; a number that is too large; current for ever; current for too long; over before it began; current without an object; current without a name; current without files; withdrawn with an end; ended with an object; text that is no text; a zero inside of text; a channel name that is too long.
- The self test holds the SHA-512 digest of `abc` and the RFC 8032 empty-message signature, and refuses that signature after one bit is changed.
- The plain laboratory run passed 1213 checks with 0 failed, and 62 calibration conditions with 0 not as defined. The address sanitizer build ran 1213 checks with 0 failed. The undefined sanitizer build ran 1213 checks with 0 failed.
- Nothing was committed.

## Decided

- The laboratory wire checks the publisher signature of a signed descriptor.
- A signed descriptor that the published vectors accept is accepted.
- A descriptor whose signature covers another name or another type is refused.
- A key without a signature is still refused.
- The signed text is the one in `packages/conformance/SPECIFICATION.md`: `PUDN-SIG-V1`, `portable-v1`, name, size, block, root, files, publisher key. Text fields are length-prefixed.
- The laboratory checks Ed25519 itself. It does not link PUDN code. SHA-512 and Ed25519 verification are in `packages/lab/src/crypto/`.
- A channel notice is accepted only when its signature fits the channel key. The signed bytes are `PUDN-NOTICE-V1|` followed by the notice body.
- A signature whose S is not below the order of the group is refused.
- The laboratory takes a channel notice only when its layout, its rules, and its signature fit.
- The layout is the one in `packages/conformance/SPECIFICATION.md`. Numbers go up to 2^53-1. Text is UTF-8 without a zero byte. The key is not all zeros.
- Kind 1, kind 2, and kind 3 follow the published notice rules. A withdrawn or ended notice has no expiry, no meta, no size, no files, and no object name.
- The published vectors are the first check. A self test also holds the SHA-512 digest of `abc` and the RFC 8032 empty-message signature.

## Open

- `real-hour` passed. That run belongs to [[handoffs/2026-12-31-hour-of-real-programs]]. This is one computer, not a physical network.
- GitHub Laboratory on dev stays red until a push.

## Exact next action

Do not push unless asked. Remaining laboratory gaps stay open.

## Links

[[src/PudnLab]] · [[grammar/c]] · [[CHANGELOG]] · [[00-INDEX]] · [[handoffs/2026-12-31-hour-of-real-programs]]

## Referenced by

- [[00-INDEX]]
- [[src/PudnLab]]
- [[CHANGELOG]]
