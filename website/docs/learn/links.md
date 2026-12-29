---
title: "Links"
description: "What a pudn:// link holds: the root, meta, name, peer, relay, and web parts, and what a .pudn descriptor file is."
level: "basic"
---

# Links

A `pudn://` link names one object and gives a client what it needs to check the bytes it receives. The link has the shape of the example below, shortened for readability. The object id after `pudn://v1/` already contains the root, and the query string repeats the root so that a parser can verify the two agree.

```text
pudn://v1/pudn:obj:v1:sha256-v1:<root>?root=<root>&meta=<meta>&name=movie.mp4&peer=192.168.1.5:47700
```

The root is the Merkle root of the object, the single value against which every block is checked. A block is a bounded piece of the object that can be verified on its own. The parser refuses a link whose object id and root disagree, so a link cannot name one object while carrying the root of another.

The meta part is a digest of the exact bytes of the descriptor, the `.pudn` file that lists the files and blocks. It is optional for the parser, because a link can name an object without carrying its descriptor. The links that a session prints always carry it. When it is present, a client can check a descriptor file against the link before it trusts the list of files inside it.

The name part is a display name. It is optional and does not change the content, because the content is verified against the root and not against the name. The peer part carries an address, written as `host:port`, where a peer may be found, and a link can list up to 8 such addresses. The relay part carries the address of a relay that may pass traffic, and a link can list up to 4. The web part carries an http or https address of a server that keeps the files. A link can list up to 4 web addresses, and the descriptor lies beside each one with `.pudn` added to its name.

Peers and relays in a link are hints. A wrong or stale address leads nowhere, and a peer that sends bad data is dropped, because every block is checked against the root. Anyone who holds the link can download the object, so the link must be shared only with people who should have the file.

A `.pudn` file is a descriptor in strict JSON. It describes one object, its files, and its blocks, and it may carry a signature made with the publisher key of the session that wrote it. A descriptor holds at most 512 files and 65536 blocks. A descriptor can be written without sharing the file, which the `create` command does, and its files can be checked with `verify`.

```bash
pudn create ./album -o album.pudn
pudn verify album.pudn ./album
```

Signing shows which session published the object, but it does not change how the content is checked. Peers are not identity-checked, and only the content is. On macOS, a `.pudn` file does not open in the desktop app when it is double-clicked, so it must be dropped on the window instead. For the way blocks are checked, see [How it works](how-it-works.md).
