---
title: "Introducing PUDN: share a file with a link and play it while it arrives"
description: "What PUDN is, what runs today, what is being built, and how to try it from source."
date: "2026-12-28"
author: "PUDN Foundation"
category: "announcement"
---

PUDN, the Pudu Data Network, is a way to share a file with a `pudn://` link. The person who holds the link can download the file, or play or read it while the rest is still arriving. The transfer runs straight between the computers that hold the pieces. Every piece is checked against a Merkle root that is part of the link, so a piece that does not match is discarded and asked for again from someone else. The project is written in Pudu, a typed language, with a native C11 engine underneath that does the byte work. Developers write their programs in Pudu, and the engine is reached without a separate process.

Several parts run today. A session can share a file or a folder, download a link or a `.pudn` descriptor, and play a file while it downloads. Pause, resume, file selection, and speed limits work on each object. A session can find peers on the local network, through addresses carried in links, through a directory of nodes, and through a router port that an open session asks the router to map. A relay can be run as a meeting point for peers that cannot reach each other directly. The Pudu package, the C library, the `pudn` command, and a JavaScript client for a local session are all present. A desktop application for macOS plays media while it downloads.

Other parts are still being built. Erasure coding, compression, causal feeds, delay-tolerant bundles, tenant controls, capability tokens, and a metrics registry exist as Pudu library code with tests, but sessions do not use them yet. A web page cannot yet join the network as a peer without a local session, Windows is not supported, and no package has been published to a registry. No public relay is operated by the project, so two strangers cannot yet meet through one unless someone runs it.

PUDN has no release, and it has not been independently audited. Its directory and router port were tested on one machine with simulated routers, and they have not been tried across separate home networks. Those limits are set out on the [limitations](../learn/limitations.md) page, and the state of each part is on the [project status](../foundation/status.md) page.

To try PUDN, clone the repository and build the engine with the script at `packages/sdk/native/pudn_sdk/build.sh`. Add the built `pudn` command to the path for the shell, then share a file with `pudn share`, and fetch the printed link on a second session with `pudn get`. The [get started](../learn/get-started.md) guide walks through these steps, and the [command line](../learn/command-line.md) page lists every option. Readers who write Pudu programs will find the calls in [Pudu sessions](../learn/pudu.md).

Feedback is welcome in the repository's issue tracker, and security problems should be reported privately through the route on the [security](../community/security.md) page. Contributions are proposed as pull requests against the `dev` branch, as described on the [contributing](../community/contributing.md) page.
