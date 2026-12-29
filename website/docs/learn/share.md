---
title: "Share a file"
description: "Share a file or a folder, read its link, rename it, sign it, and stop sharing, while the session stays open."
level: "basic"
---

# Share a file

Sharing starts a session that offers a file to peers, and the link the command prints is valid only while that session is open. A file is shared with the `share` command. The command hashes the file in the background, so the link appears once the object is known to the session.

```bash
pudn share ./movie.mp4
```

By default the published name is the file name. The `--name` option replaces it, and the `--sign` option signs the descriptor with the publisher key of the session. Both options are optional, and neither changes which bytes are shared.

```bash
pudn share ./movie.mp4 --name "Movie.mp4" --sign
```

A folder is shared in the same way, and the link then covers every file in it. A descriptor holds at most 512 files and 65536 blocks, so a folder must fit within those limits to be shared as one object.

```bash
pudn share ./album
```

The background session keeps running after the command returns. It holds the link alive and continues to seed the object. Its state lives in the folder named by `PUDN_HOME`, which is `~/.pudn` unless that variable is set. The `list` command shows every object the session holds, and `remove` forgets one object by its id.

```bash
pudn list
pudn remove <id>
```

The `stop` command ends the background session, and every object it held stops being shared. Stopping is the only way to end sharing for the whole session at once. The Pudu SDK follows the same rule: a shared link works only while its session is open, and each session must be closed once. The details are in [Pudu sessions](pudu.md).
