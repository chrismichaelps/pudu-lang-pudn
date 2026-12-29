---
title: "Read while downloading"
description: "Read the first verified bytes of a link before the whole file has arrived, using Session.addLink, awaitReady, and read."
level: "intermediate"
---

# Read while downloading

A Pudu program can read the beginning of a file before the file has fully arrived. Every byte it receives has passed verification against the link, so the read blocks until the blocks that hold those bytes are present and checked. The example below, which is taken from the repository and has its comments removed, reads the first 1024 bytes of a link and reports how many verified bytes it obtained.

```pudu
module ReadWhileDownloading

import Std.Env as Env
import Std.Io as Io
import PudnSdk
import PudnSdk.Problem {SdkError}
import PudnSdk.Session as Session

const WAIT_MILLIS: Int = 60000
const START_BYTES: Int = 1024

fn start(session: &Session.Session, link: Str) -> Result[Int, SdkError] {
  let added = Session.addLink(session, link, None)?
  let known = Session.awaitReady(session, added.id, WAIT_MILLIS)?
  let wanted = if known.totalBytes < START_BYTES { known.totalBytes } else { START_BYTES }

  Ok(Session.read(session, added.id, 0, wanted)?.length())
}

fn run(home: Str, link: Str) -> Result[Int, SdkError] {
  let session = PudnSdk.open(home)?
  let count = start(&session, link)
  Session.close(&session)

  count
}

fn main() -> Int {
  let (Some(home), Some(link)) = (Env.at(0), Env.at(1)) else {
    let _ = Io.writeErrorLine("usage: ReadWhileDownloading <absolute folder for the session> <pudn link>")
    return 2
  }

  match run(home, link) {
    case Ok(count) => {
      let _ = Io.writeLine("read " + show(count) + " verified bytes")
      0
    }
    case Err(problem) => {
      let _ = Io.writeErrorLine(problem.message)
      1
    }
  }
}
```

The program relies on four calls. `Session.addLink` starts the download, and passing `None` places the object in the session's folder, whereas `Some(folder)` names another absolute folder. `Session.awaitReady` waits until the names, sizes, and file list are known, and it returns the current report of the object. `Session.read` returns exactly the requested number of verified bytes, waiting for any blocks that are still missing, and the length it may request is limited to 67108864 bytes per call. `Session.awaitDone` is the counterpart that waits until every selected file is complete.

Reading inside a single file of a multi-file object requires one further step. The `offset` of that file, which `Session.files` reports, is added to the position that the program reads. A read never returns unverified bytes, a stopped object fails the read with the reason `Stopped`, and a wait that exceeds its limit fails with `TimedOut`. Playback in a media player is described in [Watch while it downloads](watch.md), and the mechanism that makes the wait safe is described in [How it works](how-it-works.md).
