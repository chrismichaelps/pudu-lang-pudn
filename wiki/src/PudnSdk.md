---
type: module
package: packages/sdk
tags: [module, sdk, native, javascript]
---

# PudnSdk

Mirror of `packages/sdk/src/` (`PudnSdk`, `PudnSdk.Session`, `PudnSdk.Relay`, `PudnSdk.Model`, `PudnSdk.Problem`, `PudnSdk.Client`, `PudnSdk.Sending`, `PudnSdk.Native.Engine`). The Pudu package is the primary SDK: it runs the engine inside the Pudu program through foreign calls, with no separate process or HTTP between them. Also the C11 session library `packages/sdk/native/pudn_sdk/` (`libpudn_sdk`, ABI 8, `include/pudn_sdk.h`, and the `pudn` command), and the JavaScript package `packages/sdk/js/` (`@chrismichaelps/pudn`).

## Responsibilities

- One local session per user holds up to 16384 objects, one peer port (47700 by default), one loopback HTTP gateway (47780), and a relay port (47790).
- Share files and folders, download `pudn://` links or `.pudn` descriptors, resume after restart, choose files, set speed limits, and seek early (missing blocks at the read position are fetched first).
- Find peers on the LAN (multicast discovery) and through the directory (UDP on the peer port; a session joins through any relay or another session's address, and keeps good nodes in its `directory` file). Open sessions with no advertised address ask the home router to open the peer port and close it at the end. Exchange encrypted peer traffic, and reach peers behind NAT through an encrypted relay that sees only encrypted frames.
- Gateway (`native/pudn_sdk/src/gateway.c`): `/v1/...` routes need `Authorization: Bearer <token>` read from the state folder; the gateway checks `Host` and `Origin` and answers only local origins. `/stream/` addresses need no header and support ranges.
- Command line `pudn` starts a background session when a command needs one. State is kept in `$PUDN_HOME` (default `~/.pudn`).
- Sending and circles: send to a code, a link, a contact, or a device of a circle (`pudn circle`, `pudn send --to`). See [[src/PudnSdk/Sending]] and [[subsystems/Circles]].
- Pudu package: `PudnSdk.open(home)`, `share(session, path, millis)`, and `fetch(session, link, millis)`. `PudnSdk.Session` has every call; `PudnSdk.Relay` has `open(port, reach, directory)`, `port`, `close`, `limit`, `status`, and `drain`. `PudnSdk.Reach` holds `Announced`, `Quiet`, and `ThisMachine`. `Session.network()` reports directory nodes, router port state, and address. Errors are `SdkError = { reason, message }` in `PudnSdk.Problem`.
- `PudnSdk.Client` attaches to a running `pudn` session over the gateway (the secondary choice, for sharing one session among programs). `DEFAULT_COMMAND` lives there. The JavaScript client (`connect()`) calls the same gateway routes.
- A session needs its own state folder (`InUse` otherwise). Each session is closed once; the program stops if it is used after close.
- Every handshake and awaited answer has a total time limit (`pudn_net_set_deadline`, 20 s plus the block size at 4 KiB/s; waiting for our own speed limit moves the limit only by the share of the chunk the peer really sent). Once every block is asked for, a second peer is asked for blocks more than 5 s late. Covered by the session test "a peer that barely sends".

- Web addresses: `Session.addSource(session, id, address)` and `Client.addSource`; the engine refuses servers on this machine or a private network unless the session is local only.

## Limits

- A shared object stays shared after a restart until its owner removes or pauses it. The state and download folders and shared paths must be absolute, and are refused otherwise (`session.c`).
- The directory needs an entry point to join. Its records are not signed; content is verified against the link.
- No hole punching. Peers behind NAT need a relay that someone runs, or a router port that an open session asks the router to map. The request first sends a small binary message to the gateway on port 5351, then falls back to a device search and an HTTP request (`router.c`). A router is trusted only for the port number it answers with. The project runs no public entry point or relay. The directory and router port are tested with simulated routers on one machine only.
- Peers are not identity-checked; content is. The handshake proves possession of the link key, and no identity or authentication code exists in `peer.c`.
- After the handshake a session serves only the object whose link was proven, and a paused object gives no descriptor, blocks or peer addresses while paused ("one link opens one object" in `session_test.c`).
- A browser page needs a secure context (https or localhost) and a relay it can reach. It needs no gateway.
- Browser pages and native sessions meet each other only through a relay. A browser page has no contacts (see [[src/PudnSdk/Sending]]).
- `pudn_node` holds one object per process.
- Sessions and relays that accept outside peers listen on every interface over IPv6 and IPv4 where the host has IPv6 (`pudn_net_listen_any` in `session.c` and `relay.c`); a host without IPv6 falls back to IPv4. A local-only session listens on the loopback address through `pudn_peer_listen`.

## Changes and scheduling

`Session.changes(session, since, epoch)` returns the changes of a session since a report, as `Result[Changes, SdkError]`, and `changesText` returns the same answer as JSON text. The C function is `pudn_session_changes_json`. An answer names at most 500 objects, and `ObjectInfo.number` gives the order in which the session took its objects up. A session keeps new and paused objects in the state file `added.jsonl` until the next whole save of `session.json`. A relay offers at most 512 objects. Both engines choose blocks by rarest first, with a random choice among equals, and the order of the native engine is the one written in `pick_block` in `src/transfer.c`.

A download of the native engine keeps at most sixteen connections. With sixteen known sources or fewer, none is asked to leave. With more, each source is measured for at least two seconds, and the slowest make room for sources that were not tried yet or that were more than twice as fast. A source that alone holds a missing block stays, and one that made room is not counted as failed. A speed is forgotten after one minute. At most four places at a time are being given up or are held by sources that gave nothing yet. The rules are in `src/rank.c`. Measured on one computer over the loopback interface, one run per case, with a 32 MB file, slow sources limited to 100 kB/s and fast ones to 4 MB/s, and the slow ones known first: 20 slow and 4 fast sources took 20.5 s before and 5.2 s after; 40 slow and 4 fast took 20.5 s before and 10.3 s after; 2 slow and 2 fast took 4.2 s in both cases.

The JavaScript ranking is the same ranking idea as the native engine. The JavaScript code does this now. A JavaScript download keeps at most eight connections (`MAX_SOURCES` in `packages/sdk/js/src/peer/exchange/swarm.js`). With eight known sources or fewer, none is asked to leave. With more, each seated source is measured for at least two seconds, or up to ten seconds when its blocks are large or rare (fewer than two blocks). The slowest make room for sources that were not tried yet, or for those that were more than twice as fast. A source that alone holds a missing block stays, and is not asked to leave again within ten seconds. One that made room is not counted as failed. A speed is forgotten after one minute. At most four places at a time are being given up or are held by sources that gave nothing yet. Sources are compared at most once a second. Of equals, the first known source is seated first. A source that failed and has no remembered speed gets a place only when one is free. The rules are in `packages/sdk/js/src/peer/exchange/rank.js`. The swarm in `packages/sdk/js/src/peer/exchange/swarm.js` seats, judges, and lets go of sources. The schedule in `packages/sdk/js/src/peer/exchange/schedule.js` says when a source alone holds a missing block. The JavaScript download still keeps eight connections. Measured on one computer over the loopback interface, one run per case, with a 16 MB file, block size 65536, the origin paused after the seeders held the file, slow sources limited to 100 kB/s and fast ones to 4 MB/s, and the slow ones known first. A JavaScript download kept at most eight connections. With 20 slow sources the download took 23.27 s, and the slow sources uploaded 16842752 bytes. With 20 slow and 4 fast sources the download took 10.417 s; the slow sources uploaded 5505024 bytes and the fast sources uploaded 11534336 bytes. The remaining work is recorded in [[handoffs/2026-12-31-javascript-ranking]].

## Managing downloads

The engine interface is ABI 11, which adds `pudn_add_start` and the state `PUDN_STATE_MOVING`. The actions `limits`, `goal`, `rank`, `turn`, `hurry`, `check`, `move`, `label`, and `queue` are sent to `POST /v1/manage/<action>`, with the object given as `"object"`, and `GET /v1/objects/<id>/details` returns the sources and the block map. A speed limit below the smallest usable value is raised to that value. The details of an object also name the folder where its files are or will be. A download that waits for a choice keeps that wait and the chosen files over a restart, and it counts nothing as present until it begins. The Pudu module `PudnSdk.Managing` defines the start modes and the decisions, and `Client` offers `addLinkAs`, `addDescriptorAs`, `manage`, `setQueue`, `setUsualGoal`, and `details`. The JavaScript session client offers the same actions on each object: `limit({ download, upload })`, `goal({ ratio, seconds })`, `usualGoal()`, `rank`, `turn(to)`, `hurry()`, `check()`, `moveTo(folder)`, `label(text)`, and `details()`. The client offers `setQueue({ most, patience })` and `setUsualGoal({ ratio, seconds })`. `patience` is seconds a download may wait, 0 for the usual wait, at most 86400. A speed limit of 0 means no limit of its own.

## Channels

The engine interface is ABI 11. A channel is a link that stays while what it leads to changes. Its name is an Ed25519 public key, peers meet at SHA-256 of `PUDN-CHANNEL-V1|` followed by the key, and the message `NOTE` (kind 10) carries a 16-byte mark and the best notice. Notices are signed over `PUDN-NOTICE-V1|` and come in three kinds (current, withdrawn, ended). The rules are given in the conformance specification, section Channels. The Pudu module `PudnSdk.Channels` and the JavaScript client `client.channels` expose the same actions, which the engine performs through `pudn_session_channel`. The sending of files is described in [[src/PudnSdk/Sending]].

## Relay recovery

When a relay returns after an outage, a transfer resumes quickly. A downloader that also offers the blocks it holds waits at the relay as well, and a session recognises a connection to itself by a digest of the connection, since both ends hold the same session key, and asks the relay again (`src/mirror.c` in the native engine and `src/peer/exchange/mirror.js` in the JavaScript package). A relay that gave a block within the last ten minutes is asked again after at most 2 s. A sharer joins again after 0.5 s, doubling to 5 s, with each wait shortened by chance by up to half. The JavaScript package also leaves a relayed peer that has had nothing new for 10 s. The wire protocol is unchanged. Visits to channels and to people's devices keep their own waits.

## Referenced by

- [[src/_MOC]]
- [[src/Pudn/Object/Link/ShareLink]]
- [[src/Pudn/Object/PudnFile/Portable]]
- [[src/PudnSdk/Sending]]
- [[handoffs/2026-12-31-javascript-ranking]]
- [[handoffs/2026-12-31-native-unreachable]]
