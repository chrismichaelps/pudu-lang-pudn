---
title: "How it works"
description: "How an object is split into blocks, checked against a Merkle root, exchanged after a keyed handshake, read in playback order, and saved to disk."
level: "background"
---

# How it works

This page follows a file from the first share to the saved copy. An object is the unit that PUDN shares, and it is identified by a Merkle root that the link carries. A block is the bounded unit of transfer, and a block is accepted only after it has been verified against the root.

An object is split into blocks whose size is chosen by the session when the block size is zero. Each block has a SHA-256 digest, and the digests are arranged in a Merkle tree whose root is written into the link. A block is accepted only when its digest matches a branch of the tree that leads to the root. A block that fails this check is discarded, the peer that sent it is dropped, and the block is requested again from another peer. Because of this rule, no unverified byte is returned to a reader or written as a finished file.

The handshake is the exchange by which two sessions agree on keys. Each side sends an X25519 public key together with a proof, which is an HMAC-SHA256 computed over every byte sent so far, under a key derived from the root in the link. The responder checks that proof before it answers, so a peer that does not know the link receives no reply. Session keys are then derived with HKDF-SHA256 over the X25519 shared secret, salted with the link and both greetings, and separate keys are derived for each direction. Every frame after the handshake is sealed with ChaCha20-Poly1305. A computer in the middle that lacks the link therefore cannot read or alter the traffic. The root remains the check on content, so a peer can still send bad data and be dropped without harm to the object.

A session finds peers through the local network, the addresses in links, the directory, and the router port, as described in [Find peers](find-peers.md). It then requests from those peers the blocks it still lacks, and it may take blocks from more than one peer at once. The scheduling is a matter of which block to request next and from whom, and a peer that delivers bad data loses that role. A session that has received every block of a selected file holds that file as complete.

Playback follows a different order from download. A reader asks for a byte range, and the session returns only verified bytes from that range. If the bytes are not yet present, the read waits until the blocks that hold them have arrived and been verified. This is the mechanism by which a player starts before the download ends, and it is described from the user side in [Watch while it downloads](watch.md).

Downloads are written to the folder named by `PUDN_DOWNLOADS` or by the `--to` option. The session keeps its own bookkeeping in the state folder named by `PUDN_HOME`, and a file that is not yet complete is reported as partial until its missing blocks arrive. A second session may not use the same state folder while the first is open, and an attempt to do so fails with `InUse`.
