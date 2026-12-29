---
title: "Watch while it downloads"
description: "Play a file while it downloads with pudn play, the stream address each file receives, subtitles, and the desktop app."
level: "basic"
---

# Watch while it downloads

PUDN can play a file before its download has finished, because the player reads only the bytes that are already present and verified. A read that reaches bytes not yet received waits for the blocks that hold them. Playback therefore starts early and continues at the pace of the download.

The film on this page is itself a PUDN object of 57 blocks of 65536 bytes, described on the [pages as objects](page-objects.md) page. The browser's player asks for a range of bytes, and the site's script answers that request from blocks that it checks one at a time. When the viewer skips ahead, the blocks for that moment are fetched first. The row under the film shows which blocks have arrived. These blocks come from the web server of the site, whereas `pudn play` takes them from peers. The film also has a PUDN link of its own, offered under the player as "Open this film in the PUDN app". The site publishes the descriptor beside the file, at `/public/film.mp4.pudn`, and it answers requests for a part of the file with status 206, so the desktop app streams the film from the site.

The `play` command accepts a link, a `.pudn` file, or the id of an object that the session already holds. It waits until the names and sizes of the object are known, then opens the stream address of the object with the system opener. That opener is `open` on macOS and `xdg-open` on Linux.

```bash
pudn play "pudn://v1/..."
```

The `--print` option writes the stream address to standard output instead of opening it, which is useful when a different player is wanted.

```bash
pudn play "pudn://v1/..." --print
```

Each file of an object has its own stream address, given as `streamUrl`. The address is served by the local gateway on `127.0.0.1` and supports HTTP ranges, so a media player can seek within the file. Requests to stream addresses need no authorization header. The gateway opens video, audio, images other than SVG, PDF, plain text, WebVTT, and JSON in place. Every other published type is sent as a download, and every file except PDF carries a Content-Security-Policy sandbox header.

Subtitles are shared with the video as `.srt` or `.vtt` files, and the desktop app reads them in the same way. The standalone player accepts the subtitle file through its `--sub` option when it publishes a file, as in the command below, where `pudn_player` is the built executable of the player package.

```bash
./packages/player/native/pudn_player/pudn_player ./movie.mp4 --publish movie.pudn --sub movie.srt
```

The macOS desktop app plays a file while it downloads. Its player offers seeking, speed control, volume, full screen, and movement to the next or previous file. A link is added with the plus button, and files are added by dropping them on the window. The desktop app is signed for this computer only, so other people's Macs show a warning when they open it. The code route to the same result is described in [Read while downloading](read-while-downloading.md).
