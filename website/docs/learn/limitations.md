---
title: "Limitations"
description: "What PUDN cannot do yet, and the known limits of the engine, the SDK, the desktop app, and the network."
level: "background"
---

# Limitations

PUDN is early software, and several of its limits follow directly from design choices that have not yet been made. The network limits come first, because they determine whether two parties can connect at all. The project does not run a public entry point or relay, so strangers can meet only when someone has deployed one. Peers behind NAT have no hole punching, and they need a relay or the router port that an open session opens for itself. Listeners accept IPv4 only. The directory and router port were tested on one machine with simulated routers, and the project has not yet been tried between separate home networks by outside people.

The session model imposes its own constraints. A shared link works only while its session is open, and paths given to the engine must be absolute. Each session needs a state folder of its own, and two sessions cannot share one. The `pudn_node` program holds one object per process. A web page cannot act as a peer on its own, because it needs a local session.

The platform support is narrow. The engine builds with a C11 compiler on macOS and Linux, and Windows is not supported yet. The desktop app is built for macOS only, and the project has not tried it on Linux or Windows. The app is signed for this computer alone, so other people's Macs warn about it unless it is signed with a Developer ID. Its network and relay settings take effect at the next start, and double-clicking a `.pudn` file does not open it on macOS.

Release status also limits use. No release has been published, every component is built from source, and the Pudu package is not published to a registry. The JavaScript package is not on the public npm registry, so it must be installed from a checkout. Peers are not identity-checked, and content is checked against the link. The status of each capability is listed in [Project status](../foundation/status.md), and the security boundary is described in [Security](security.md).

The browser route has been measured on one Apple silicon machine over loopback, where 20 MB passed through a relay into a native desktop browser page in about 0.35 seconds. That figure describes one machine and should not be generalized. The browser route has not been tested in Safari, on real phones, across separate networks, on Windows, or through a public relay.
