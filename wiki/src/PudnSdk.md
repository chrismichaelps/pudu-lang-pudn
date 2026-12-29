---
type: module
package: packages/sdk
tags: [module, sdk, native, javascript]
---

# PudnSdk

Mirror of `packages/sdk/src/` (`PudnSdk`, `PudnSdk.Session`, `PudnSdk.Relay`, `PudnSdk.Model`, `PudnSdk.Problem`, `PudnSdk.Client`, `PudnSdk.Native.Engine`). The Pudu package is the primary SDK: it runs the engine inside the Pudu program through foreign calls, with no separate process or HTTP between them. Also the C11 session library `packages/sdk/native/pudn_sdk/` (`libpudn_sdk`, ABI 2, `include/pudn_sdk.h`, and the `pudn` command), and the JavaScript package `packages/sdk/js/` (`@chrismichaelps/pudn`).

## Responsibilities

- One local session per user holds up to 512 objects, one peer port (47700 by default), one loopback HTTP gateway (47780), and a relay port (47790).
- Share files and folders, download `pudn://` links or `.pudn` descriptors, resume after restart, choose files, set speed limits, and seek early (missing blocks at the read position are fetched first).
- Find peers on the LAN (multicast discovery) and through the directory (UDP on the peer port; a session joins through any relay or another session's address, and keeps good nodes in its `directory` file). Open sessions with no advertised address ask the home router to open the peer port and close it at the end. Exchange encrypted peer traffic, and reach peers behind NAT through an encrypted relay that sees only encrypted frames.
- Gateway (`native/pudn_sdk/src/gateway.c`): `/v1/...` routes need `Authorization: Bearer <token>` read from the state folder; the gateway checks `Host` and `Origin` and answers only local origins. `/stream/` addresses need no header and support ranges.
- Command line `pudn` starts a background session when a command needs one. State is kept in `$PUDN_HOME` (default `~/.pudn`).
- Pudu package: `PudnSdk.open(home)`, `share(session, path, millis)`, and `fetch(session, link, millis)`. `PudnSdk.Session` has every call; `PudnSdk.Relay` has `open(port, reach, directory)`, `port`, `close`, `limit`, `status`, and `drain`. `PudnSdk.Reach` holds `Announced`, `Quiet`, and `ThisMachine`. `Session.network()` reports directory nodes, router port state, and address. Errors are `SdkError = { reason, message }` in `PudnSdk.Problem`.
- `PudnSdk.Client` attaches to a running `pudn` session over the gateway (the secondary choice, for sharing one session among programs). `DEFAULT_COMMAND` lives there. The JavaScript client (`connect()`) calls the same gateway routes.
- A session needs its own state folder (`InUse` otherwise). Each session is closed once; the program stops if it is used after close.
- Every handshake and awaited answer has a total time limit (`pudn_net_set_deadline`, 20 s plus the block size at 4 KiB/s; waiting for our own speed limit moves the limit only by the share of the chunk the peer really sent). Once every block is asked for, a second peer is asked for blocks more than 5 s late. Covered by the session test "a peer that barely sends".

## Limits

- A shared link works only while its session is open. Paths must be absolute.
- The directory needs an entry point to join. Its records are not signed; content is verified against the link.
- No hole punching. Peers behind NAT need a relay that someone runs, or the router port an open session opens. The project runs no public entry point or relay. The directory and router port are tested with simulated routers on one machine only.
- Peers are not identity-checked; content is.
- After the handshake a session serves only the object whose link was proven, and a paused object gives no descriptor, blocks or peer addresses while paused ("one link opens one object" in `session_test.c`).
- The browser page must be served from this computer or localhost, and both browsers must reach the same gateway.
- Browser and native sessions do not transfer to each other directly.
- `pudn_node` holds one object per process.
- Listeners are IPv4.

## Referenced by

- [[src/_MOC]]
- [[src/Pudn/Object/Link/ShareLink]]
- [[src/Pudn/Object/PudnFile/Portable]]
- Web addresses: `Session.addSource(session, id, address)` and `Client.addSource`; the engine refuses servers on this machine or a private network unless the session is local only. Interface version 6; web addresses were added in version 3, the relay controls in version 5, and the activity report (`Session.activity`, `pudn_session_activity_json`) in version 6.
