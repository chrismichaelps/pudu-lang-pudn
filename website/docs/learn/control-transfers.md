---
title: "Control transfers"
description: "Pause and resume an object, choose which files to download, cap the speed, add a peer, and remove an object."
level: "advanced"
---

# Control transfers

Each object in a session can be paused, resumed, narrowed to some of its files, and removed. The session as a whole can also carry speed caps. These controls act on the object while it stays in the session, so a paused object keeps its verified blocks and resumes from them.

The `pause` command stops an object from transferring, and `resume` continues it. The same command also retries an object that stopped with an error, which makes `resume` the usual recovery step after a network failure.

```bash
pudn pause <id>
pudn resume <id>
```

In Pudu the equivalent calls are `Session.pause(session, id)` and `Session.resume(session, id)`, and in JavaScript they are `object.pause()` and `object.resume()`.

The `select` command downloads only the files at the given indexes. The indexes are file numbers as `pudn files <id>` reports them, and an empty selection means every file. The `get` command accepts the same `--files` option when a download starts. Selection is written as a list of comma-separated numbers, and in Pudu `Session.select(session, id, indexes)` takes an array of the same numbers.

```bash
pudn select <id> --files 0,2
```

The `limit` command caps the speed of the whole session in bytes per second. A limit given with no value means no limit. The C header states that a limit below 32768 bytes per second is raised to that value, so a smaller figure does not produce a slower transfer than that floor. In Pudu, `Session.setLimits(session, download, upload)` sets the same caps, where 0 means no limit and a negative value is refused.

```bash
pudn limit --down 1048576 --up 524288
```

Peers may also be offered to a single object by address. In Pudu the call is `Session.addPeer(session, id, address)`, and in JavaScript it is `object.addPeer('host:port')`. The command line has no equivalent command. Other routes by which peers are found are described in [Find peers](find-peers.md).

The `remove` command forgets an object. With `--delete` it also deletes a finished download from disk, and it never deletes the original file that was shared. The Pudu call `Session.remove(session, id, deleteData)` offers the same choice. Because deletion cannot be reversed, the object id should be checked with `pudn list` first.

```bash
pudn remove <id>
pudn remove <id> --delete
```
