---
title: "Command line"
description: "Every pudn command with its arguments, its options, the environment variables, the default ports, and the state folder."
level: "intermediate"
---

# Command line

The `pudn` command is built from `packages/sdk/native/pudn_sdk` by the build script described in [Get started](get-started.md). Each command talks to a background session through a local gateway, and that session is started by the first command that needs one. The table below lists every command with the arguments and options that its usage line accepts.

| Command | Purpose |
| --- | --- |
| `share <file-or-folder> [--name N] [--sign]` | Share it and print its link |
| `get <link\|file.pudn> [--to DIR] [--files 0,2] [--detach]` | Download, then keep seeding |
| `play <link\|file.pudn\|id> [--print]` | Watch while it downloads |
| `list [--json]` | Show every object |
| `info <id>` | Show one object as JSON |
| `files <id>` | Show its files as JSON |
| `select <id> [--files 0,2]` | Choose files; none means all |
| `pause <id>` | Stop transferring |
| `resume <id>` | Continue, or retry after an error |
| `remove <id> [--delete]` | Forget it; `--delete` also deletes a finished download |
| `limit [--down BYTES] [--up BYTES]` | Cap the speed per second; no value means none |
| `create <file-or-folder> [-o out.pudn] [--sign]` | Write a descriptor without sharing |
| `verify <file.pudn> <file-or-folder>` | Check files against a descriptor |
| `daemon [--relay H:P,...] [--directory H:P,...] [--no-discovery]` | Run the session in the foreground |
| `stop` | Stop the background daemon |
| `relay [--port N] [--certificate F --key F] [--rate BYTES] [--rate-per-host BYTES] [--connections-per-host N] [--drain SECONDS] [--status-port N] [--directory H:P,...] [--no-discovery]` | Run a relay and directory entry point |

The command also accepts `help`, `--help`, and `--version`. The `get` command, when given `--files`, waits until the object is known and then selects the named files before it continues. Its `--detach` option prints the id and returns without waiting for the download to finish. The `get`, `remove`, and `limit` commands are explained further in [Control transfers](control-transfers.md), and the `relay` command in [Run a relay](run-a-relay.md).

| Option | Used for |
| --- | --- |
| `--name N` | The published name in `share` |
| `--sign` | Signs the descriptor in `share` and `create` |
| `--to DIR` | The download folder in `get` |
| `--files 0,2` | File indexes, separated by commas |
| `--detach` | In `get`, prints the id and returns without waiting |
| `--print` | Prints the stream address in `play` instead of opening it |
| `--json` | JSON output in `list` |
| `--delete` | Also deletes a finished download in `remove` |
| `-o FILE`, `--output FILE` | The descriptor file written by `create` |
| `--down BYTES`, `--up BYTES` | Speed caps in `limit` |
| `--web URL` | A web address that keeps the same files, written into the link, in `share` |
| `--relay H:P,...` | Up to four relays to be reachable through |
| `--advertise H:P` | The address to put in links |
| `--directory H:P,...` | Directory entry points |
| `--no-discovery` | Announce nothing on the local network |
| `--port N` | The listening port in `relay` |
| `--certificate F`, `--key F` | PEM certificate and key for TLS on the relay's port, on Linux |
| `--rate BYTES` | Bytes per second for all relay clients together; no value means no limit, and a value below 16384 is raised to 16384 |
| `--rate-per-host BYTES` | Bytes per second for each address that downloads through the relay; IPv6 is counted per /64 |
| `--connections-per-host N` | Connections allowed from one address, 32 by default |
| `--drain SECONDS` | On the first stop signal, wait up to this long for open transfers |
| `--status-port N` | A JSON status on 127.0.0.1 only |

Several environment variables supply the same settings. The table below gives each one with its meaning. A command-line option takes precedence over the variable that carries the same setting.

| Variable | Meaning |
| --- | --- |
| `PUDN_HOME` | The state folder, `~/.pudn` by default |
| `PUDN_DOWNLOADS` | The default download folder |
| `PUDN_LOCAL_ONLY=1` | Accept peers from this machine only |
| `PUDN_NO_DISCOVERY=1` | Announce nothing |
| `PUDN_ADVERTISE` | `host:port` to put in links |
| `PUDN_RELAY` | Up to four `host:port` values of relays to use, separated by commas |
| `PUDN_DIRECTORY` | Comma-separated `host:port` entry points |

The default ports are 47700 for peers, 47780 for the gateway on loopback only, and 47790 for a relay. The state folder holds the session's token, its objects, and its descriptors, and it is the folder that the background session reopens when the next command runs. Examples of the three most common commands follow.

```bash
pudn share ./movie.mp4
pudn get "pudn://v1/..." --to ~/Videos
pudn play "pudn://v1/..."
```
