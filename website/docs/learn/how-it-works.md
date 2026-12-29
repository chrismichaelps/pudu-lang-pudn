---
title: "How it works"
description: "How an object is split into blocks, checked against a Merkle root, exchanged after a keyed handshake, read in playback order, and saved to disk."
level: "background"
---

# How it works

This page follows a file from the first share to the saved copy. An object is the unit that PUDN shares, and it is identified by a Merkle root that the link carries. A block is the bounded unit of transfer, and a block is accepted only after it has been verified against the root.

An object is split into blocks whose size is chosen by the session when the block size is zero. Each block has a SHA-256 digest, and the digests are arranged in a Merkle tree whose root is written into the link. A block is accepted only when its digest matches a branch of the tree that leads to the root. A block that fails this check is discarded, the peer that sent it is dropped, and the block is requested again from another peer. Because of this rule, no unverified byte is returned to a reader or written as a finished file.

The handshake is the exchange by which two sessions agree on keys. Each side sends a 72 byte hello. The hello carries the magic `PSW2`, 32 bits of capability flags in big-endian order, a 32-byte X25519 public key, and a 32-byte proof. The client sends its hello first, and the server replies with its own. The link key is the SHA-256 digest of the label `PUDN-LINK-V1|` followed by the root in hexadecimal. Each proof is an HMAC-SHA256 under that link key, computed over a role label and the bytes of the hello that precede the proof, and the server checks the client proof before it answers. The server tries the roots of the objects it holds and closes the connection without an answer when none matches. Session keys are derived with HKDF-SHA256 from the X25519 shared secret, with a salt that is an HMAC over both hellos, and separate keys are derived for each direction. Frames are sealed with ChaCha20-Poly1305. A computer in the middle that lacks the link cannot pose as a peer or change the capability flags. The handshake does not identify a person or a device, because anyone who holds the link can pass the check. After the handshake, a session serves only the object whose link was proven, and a paused object gives no descriptor, blocks or peer addresses until it resumes.

A session finds peers through the local network, the addresses in links, the directory, and the router port, as described in [Find peers](find-peers.md). It then requests from those peers the blocks it still lacks, and it may take blocks from more than one peer at once. The scheduling is a matter of which block to request next and from whom, and a peer that delivers bad data loses that role. A session that has received every block of a selected file holds that file as complete.

Playback follows a different order from download. A reader asks for a byte range, and the session returns only verified bytes from that range. If the bytes are not yet present, the read waits until the blocks that hold them have arrived and been verified. This is the mechanism by which a player starts before the download ends, and it is described from the user side in [Watch while it downloads](watch.md).

Downloads are written to the folder named by `PUDN_DOWNLOADS` or by the `--to` option. The session keeps its own bookkeeping in the state folder named by `PUDN_HOME`, and a file that is not yet complete is reported as partial until its missing blocks arrive. A second session may not use the same state folder while the first is open, and an attempt to do so fails with `InUse`.
