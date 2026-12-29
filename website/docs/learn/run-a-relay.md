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

A session may name up to four relays, separated by commas, as in `pudn daemon --relay a.example:443,b.example:47790`. It registers at all of them, its links name all of them, and a download whose relay disappears goes on through another.

In Pudu, `PudnSdk.Relay.open(port, reach, &directory)` starts a relay in the program. The port may be 0, which asks for a free one, and the reach value decides whether the relay is announced. `Relay.port` returns the port in use, and `Relay.close` stops the relay. A relay must be closed once, as a session must be. `Relay.limit(relay, total, each, connections)` sets the same rate and connection limits as the command line, `Relay.status(relay)` returns the status described below as `Model.RelayStatus`, and `Relay.drain(relay, millis)` drains the relay.

A relay sees only encrypted frames. The two peers derive their session keys in a handshake that is authenticated with a value taken from the link, and the frames are sealed with ChaCha20-Poly1305. The relay therefore cannot read the content, and a relay without the link cannot read or change the traffic. A relay does still see which addresses connect and when they connect, and an operator should decide whether that exposure is acceptable before running one.

A relay also accepts a WebSocket connection, as RFC 6455 defines it without extensions, on the same port. The bytes carried in the WebSocket are the same as those carried over the plain connection, and the relay still cannot read the content. A browser page can reach a relay only through this route, and an https page needs a relay reached over TLS, as the next section describes.

## TLS on the relay's own port

On Linux the relay answers TLS on its own port. It takes a certificate and a private key in PEM files that the user running the relay can read:

```bash
pudn relay --port 443 --certificate certificate.pem --key key.pem
```

The relay accepts TLS 1.2 or newer. TLS clients and plain clients share the port, and the relay tells them apart by the first bytes they send. PUDN does not obtain certificates itself. Any issuer's usual renewal tool can renew the files. The relay checks the files every five seconds and takes up a renewed certificate without a restart, so open connections stay up. If a renewal is still being written when the relay reads it, the relay keeps the old certificate in use until the new one is complete.

TLS hides the traffic from the network between a client and the relay, and it proves the relay's name to the client. The PUDN session inside TLS is encrypted between the two peers, so the relay never sees the content. It still sees the addresses that connect, the meeting id, and the times and sizes of the traffic. A relay given as a host name with port 443 is always reached through TLS 1.2 or newer carrying a WebSocket, by native programs and by browser pages alike. The certificate chain and the name are checked against the system's trust store, and there is no fallback to a plain connection. An address written in digits on port 443, and every other port, stays plain. The PUDN session inside is encrypted end to end in either case. The Node.js runtime of the JavaScript package follows the same rule. HTTP proxies that need a CONNECT request are not supported.

The relay accepts up to 512 connections, and by default no more than 32 from one host. The option `--connections-per-host N` changes the second figure. Bandwidth is capped only when the operator asks. The option `--rate BYTES` sets the total in bytes per second for all clients together, and `--rate-per-host BYTES` sets the figure for each address that downloads through the relay. IPv6 addresses are counted per /64. A rate below 16384 bytes per second is raised to 16384. A relay behind a proxy sees one address for all its clients, so the connection limit should be raised and the per-host rate left out.

On systems other than Linux, put a TLS proxy in front of the relay. The proxy takes the TLS connection and passes the plain bytes on, and the relay behaves as it does without TLS.

## Stopping, draining and status

With `--drain SECONDS`, the first stop signal makes the relay give up its port at once, so that a new relay can start on it. The relay then takes no new clients, closes the registrations of its sharers so that they register again, and waits up to the given number of seconds for open transfers. A second signal ends it at once. Without `--drain` the relay stops at once.

The option `--status-port N` opens an HTTP port on 127.0.0.1 only. Any request to it receives a JSON document with the fields `uptimeSeconds`, `draining`, `connections`, `connectionLimit`, `sharers`, `offers`, `pairs`, `pairsTotal`, `notFoundTotal`, `refusedTotal`, `bytesTotal`, `rateLimit`, `hostRateLimit`, and, when TLS is on, `certificateSecondsLeft`. The document holds no address and no object identifier.

The directory `packages/sdk/deploy/relay` holds two files that run a relay with nothing else inside. The service file sets a total rate of 100 Mbit/s, a rate of 20 Mbit/s for each address, a drain of 60 seconds, and a status port at 47791. `Containerfile` builds an image for any container host, and `pudn-relay.service` runs the relay under systemd on a Linux server. The commands for each are in the header of its file.
