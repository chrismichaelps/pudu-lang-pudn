---
title: "About PUDN"
description: "What PUDN is, the problem it addresses, how a transfer proceeds, what it can do today, its architecture, and its present limits."
---

# About PUDN

PUDN, the Pudu Data Network, is a peer-to-peer data network. A file in PUDN is named by its content rather than by a server or a place, and the file moves directly between the computers that hold it. A reader can begin to play or read the file before every part of it has arrived. The project is written in Pudu, a typed language, and its byte-level work is done by a native engine written in C11.

## The problem it addresses

A file that is kept on one server is only as available, as fast, and as trustworthy as that server. When the server is slow or unreachable, the file cannot be obtained, and a reader has no means of confirming that the bytes received are the bytes that were published. The address of the file also fixes its location. A link that names a server and a path continues to name that place even after the file has been copied elsewhere, and it does not say which content the place holds.

Large files add a further difficulty, because most transfers deliver a file only when it is complete. PUDN is designed so that availability, verification, and early use come from one mechanism.

## Content as identity

An object is the unit that PUDN shares. It is a file or a folder, and it is identified by the digests of the bytes it contains. The object is divided into blocks, each of which can be checked on its own. Every block has a SHA-256 digest, which is a fixed-length fingerprint of the block's bytes, and the digests of the blocks are arranged in a Merkle tree. The root of that tree is a single value that depends on every block of the object, and it is the value a link carries.

A descriptor is a `.pudn` file. It is written in strict JSON and lists the files of the object and their blocks, and it may carry a signature from the session that wrote it. The link itself has the form `pudn://v1/` followed by the object identifier, with query parameters that repeat the root and carry the optional digest of the descriptor, a display name, and hints about peers and relays. The identity of the object is therefore the root, and the link is the means of naming it.

The consequence of this design is that the source of a block need not be trusted for the block's content to be trusted. A block that is received from any peer is hashed, and its digest is compared with the place the block occupies in the tree that leads to the root. A block that fails the comparison is discarded, the peer that sent it is dropped, and the block is requested again from another peer. Any peer can therefore take part in a transfer, because a peer that supplies wrong bytes cannot cause those bytes to be used.

## How a transfer proceeds

A session first has to find peers that hold the object. It can do so through the local network, where an announcement carries a tag derived from the object identifier, so that the announcement does not reveal the name of the file. It can also use addresses that a link carries as hints. The directory is a set of nodes that answer lookups for link identifiers, and a session joins it through an entry point. A relay can serve as a meeting point for two peers that cannot reach each other directly, and an open session may ask the home router to open its peer port.

Once a connection is made, the two sides perform a handshake bound to the link. Each side sends an X25519 public key together with a proof, an HMAC-SHA256 computed under a key derived from the root, and the responder checks that proof before it replies. Session keys are derived from the shared secret with HKDF-SHA256, and every frame after the handshake is sealed with ChaCha20-Poly1305. A party that does not hold the link cannot complete the handshake, so it receives no answer.

After the handshake, the session requests the blocks it still lacks, and it can request them from several peers at the same time. Each block is verified as it arrives, and only verified blocks are written to disk or returned to a reader. Playback follows a different order from the download. A reader asks for a byte range, and the session returns that range once its blocks are present and verified. The consequence is that a media player can begin while the file is still arriving, and it reads the parts of the file in the order in which it needs them.

## What it can do today

The repository provides the following capabilities as running software. A session can share a single file or a folder and produce its link, and it can download any link or `.pudn` descriptor into a folder of the user's choice. A download can be played while it arrives, and a player receives subtitles from `.srt` or `.vtt` files shared alongside a video. The files of an object can be selected individually, so that only the chosen files are transferred. Each object can be paused and resumed, and the whole session can be given download and upload limits in bytes per second.

Descriptors can be signed by the session that creates them, and a descriptor can be created without sharing its file. The same session can be driven from three programming surfaces: a Pudu package, a C library, and a JavaScript client that talks to a local session. A `pudn` command offers the same operations from a terminal. A desktop application for macOS combines a library of shared and downloading items with a player that plays while the download continues.

## Architecture

The repository contains four packages, each with its own responsibility. The table below lists them. The core package is the reference model of verification, descriptors, links, and scheduling, and the player package is the engine that probes media and serves verified byte ranges over HTTP. The sdk package is the surface that programs use, and the desktop package is the macOS application built on that surface.

| Package | Responsibility |
| --- | --- |
| core | Block verification over Merkle trees, descriptors, links, scheduling, and a native accelerator |
| player | Media probing, subtitle conversion, verified range streaming, and peer block exchange |
| sdk | The Pudu package, the `libpudn_sdk` library, the `pudn` command, and the JavaScript client |
| desktop | The macOS application, its player, and its library of downloads |

Programs in PUDN are written in Pudu, a typed language, and the Pudu package runs the native engine inside the program. The architectural record for the native component, ADR-0002 in the repository, states the reason. The byte-oriented work, which includes chunking with a rolling hash, bulk SHA-256 hashing, Merkle root computation, and erasure coding, benefits from compiled C11 code that can use hardware instructions. The same record keeps a pure Pudu path for the case in which the native library is unavailable, so the portability of the language is preserved.

## This website as an example

Every page of this website is published as a PUDN object, and so are its style sheets, scripts, fonts, pictures, and the search program. A page is cut into blocks, and the parts that pages share are padded so that they have the same digest everywhere. A returning reader receives only the blocks the browser lacks. A page is read while its blocks arrive, and each block is checked before it is used. The mechanism and its limit are described on the [pages as objects](../learn/page-objects.md) page.

## Scope and present limits

PUDN has no release. The packages are built from source, and no package has been published to a registry. The interfaces are not yet frozen, and the repository makes no compatibility promise for them. The project does not operate a public relay, so two strangers cannot meet through one unless someone runs it. Windows is not supported, and the desktop application is built for macOS only. A web page cannot yet take part in the network as a peer, because it needs a local session to do so.

The security design has not been audited by an outside party, and the directory and the router port were tested on one machine with simulated routers rather than across the internet. The [project status](status.md) page lists each capability with its state, and the [limitations](../learn/limitations.md) page describes the constraints in full.

## License and governance

PUDN is published under the Apache License 2.0, and the full text is in the repository's [LICENSE](https://github.com/chrismichaelps/pudu-lang-pudn/blob/dev/LICENSE) file. The source is hosted in the repository at [github.com/chrismichaelps/pudu-lang-pudn](https://github.com/chrismichaelps/pudu-lang-pudn). The visual identity of the project, including its mark and colors, is described on the [brand](brand.md) page. Contributions, security reports, and the code of conduct are described on the [community](../community/index.md) page.
