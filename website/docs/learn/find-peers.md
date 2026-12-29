---
title: "Find peers"
description: "How a session finds peers on the local network, through addresses in links, through the directory, and through a router port."
level: "advanced"
---

# Find peers

A peer is another session that holds some or all of an object, and a session can find peers in four ways. Each of these routes can be disabled, and the network state of a session reports which of them are in use. The routes are discussed in the order in which a session normally tries them.

The first route is the local network. A session announces itself with LAN multicast. The announcement has the form `PUDN2`, followed by the tag, the peer port, and the HTTP port. The tag is the SHA-256 hash of `PUDN-LAN-V1|` followed by the object identifier. It hides the identifier from anyone without the link, but the tag does not change between announcements, so an observer can see that the same object is announced again. The announcement never carries the file name. The route is turned off with the `--no-discovery` option or with `PUDN_NO_DISCOVERY=1`.

The second route is the address carried in the link. A link may contain `peer=host:port` values, and a client tries those addresses when it fetches the object. The `--advertise` option, or the `PUDN_ADVERTISE` variable, sets the address that a session writes into the links it creates. That setting is needed when the address that others can reach differs from the address that this computer sees.

The third route is the directory. The directory lets a session find peers for a link that carries only the ids of its object. It runs over UDP on the same port number as the peer port, and a session needs at least one entry point to join it. An entry point is a relay or another session's address, and it is given with `--directory HOST:PORT`, with the `PUDN_DIRECTORY` variable, or with the `directory` field of the session options in Pudu. Nodes that answered are saved in a file named `directory` in the state folder, so a later start needs no entry point.

The directory keeps a record for 30 minutes and renews it every 10 minutes. Names are never published, and an announcer can register only its own address. Records are not signed, so the directory adds no trust, and downloaded content is still checked against the link. A session with `Quiet` reach, or one that is local only, never uses the directory.

The fourth route is the router port. An open session with no advertised address asks the home router to open the peer port, and it closes that port again when it ends. The network state reports whether the router port is open. The `network` call in Pudu returns the directory node count, that router state, and the address, and the gateway reports the same values in the `network` field of `/v1/status`. Both fields are empty or false while the state is unknown.

The directory and the router port were tested on one machine with simulated routers, and they have not been tested across the real internet. Peers that still cannot reach each other need a relay, which is described in [Run a relay](run-a-relay.md).
