---
title: "Run a relay"
description: "Run a relay as a meeting point for peers behind NAT and as a directory entry point, and state what a relay can and cannot see."
level: "advanced"
---

# Run a relay

A relay is a meeting point. Two peers that cannot reach each other directly can both reach a relay, which passes their traffic between them. A relay also serves as an entry point to the directory, so it helps a session join the network as well as carry traffic. The project does not run a public relay, and strangers can meet through one only after someone has started it.

The `relay` command starts a relay. Its default port is 47790, and without the `--no-discovery` option the relay is also a directory entry point on the same port over UDP. Other entry points are given with `--directory`, and the `--no-discovery` option keeps the relay out of the directory and off the local network.

```bash
pudn relay --port 47790 --directory 192.0.2.10:47790,192.0.2.11:47790 --no-discovery
```

A session reaches a relay through its own relay option. The `daemon` command runs a session in the foreground with a relay given by `--relay`, and `PUDN_RELAY` gives the same setting to the background session that other commands start. The address is then written into the links the session creates, as a `relay` part of each link.

```bash
pudn daemon --relay relay.example:47790
```

In Pudu, `PudnSdk.Relay.open(port, reach, &directory)` starts a relay in the program. The port may be 0, which asks for a free one, and the reach value decides whether the relay is announced. `Relay.port` returns the port in use, and `Relay.close` stops the relay. A relay must be closed once, as a session must be.

A relay sees only encrypted frames. The two peers derive their session keys in a handshake that is authenticated with a value taken from the link, and the frames are sealed with ChaCha20-Poly1305. The relay therefore cannot read the content, and a relay without the link cannot read or change the traffic. A relay does still see which addresses connect and when they connect, and an operator should decide whether that exposure is acceptable before running one.

A relay also accepts a WebSocket connection, as RFC 6455 defines it without extensions, on the same port. The bytes carried in the WebSocket are the same as those carried over the plain connection, and the relay still cannot read the content. A browser page can reach a relay only through this route, and an https page needs the TLS proxy described in [JavaScript](javascript.md).
