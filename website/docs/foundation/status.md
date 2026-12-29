---
title: "Project status"
description: "The release state, supported systems, and which parts of PUDN run today, which are being built, and which have not started."
---

# Project status

PUDN has no release. Every component is built from source, and no version has been published to a registry. The Pudu packages declare the language range `>=0.1.6 <0.2.0`, and Pudu 0.1.6 is needed to run them. The interfaces are not yet frozen, and the repository makes no compatibility promise for them.

The table below lists what runs today. Each line refers to behaviour that the repository's packages provide, and the tests in the repository exercise the same functions.

| Area | Status |
| --- | --- |
| Sharing files and folders | Runs |
| Downloading `pudn://` links and `.pudn` files | Runs |
| Playing or reading while the download runs | Runs |
| Pause, resume, file selection, and speed limits | Runs |
| Discovery on the local network | Runs |
| Directory of nodes | Runs |
| Relay | Runs |
| Router port mapping | Runs |
| Signed descriptors | Runs |
| Pudu SDK | Runs |
| C library | Runs |
| `pudn` command | Runs |
| JavaScript client for a local session | Runs |
| Browser developer tools | Runs, installed from source |
| macOS desktop app | Runs |

Several capabilities exist as Pudu library code with tests, but sessions do not use them yet. These are erasure coding and compression, causal feeds and sync, delay-tolerant bundles, the tenant control plane and quotas, capability tokens and policies, and the metrics registry. They are being built and are not part of what a session does today.

Some capabilities have not started. A web page cannot take part directly as a peer, a session cannot run on Windows, no package is published to a registry, and no public relay is operated by the project.

The engine builds with a C11 compiler on macOS and Linux, and Windows is not yet supported. The macOS desktop app is signed for the machine that builds it. The limits of each area are stated in [Limitations](../learn/limitations.md).
