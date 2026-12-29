---
title: "Pudu sessions"
description: "Open a session in a Pudu program, share, fetch, and close it, and handle the errors each call can return."
level: "intermediate"
---

# Pudu sessions

The Pudu package `PudnSdk` runs the native engine inside the program, so the program is written entirely in Pudu. No separate `pudn` process runs beside it, and no HTTP connection sits between the program and the engine. A session is the unit of state: it owns a state folder, opens a peer port, and holds the objects that the program shares or downloads.

The program requires Pudu 0.1.6 and a built `libpudn_sdk` on the library path, as described in [C library](c.md). The package is added to the project's `pudu.toml` through a path dependency whose path ends in `src`, and `pudu install` then resolves it. When the library is missing, `PudnSdk.open`, `Session.open`, and `Relay.open` return an error with the reason `NoEngine`, so the program keeps running and can report the problem.

```toml
[dependencies]
pudn = { path = "<checkout>/packages/sdk/src" }
```

The first complete program is the share example from the repository. It opens a session under an absolute folder, shares a path, prints the link and the stream address, and keeps the session open until Enter is pressed. The session is closed before the program returns, whether the share succeeded or not.

```pudu
module ShareAndPlay

import Std.Env as Env
import Std.Io as Io
import PudnSdk
import PudnSdk.Problem {SdkError}
import PudnSdk.Session as Session

const WAIT_MILLIS: Int = 600000

fn serve(session: &Session.Session, path: Str) -> Result[(), SdkError] {
  let shared = PudnSdk.share(session, path, WAIT_MILLIS)?
  let _ = Io.writeLines(&[shared.link, shared.streamUrl, "Press Enter to stop."])
  let _ = readLine()

  Ok(())
}

fn run(home: Str, path: Str) -> Result[(), SdkError] {
  let session = PudnSdk.open(home)?
  let served = serve(&session, path)
  Session.close(&session)

  served
}

fn main() -> Int {
  let (Some(home), Some(path)) = (Env.at(0), Env.at(1)) else {
    let _ = Io.writeErrorLine("usage: ShareAndPlay <absolute folder for the session> <absolute path to share>")
    return 2
  }

  match run(home, path) {
    case Ok(_) => 0
    case Err(problem) => {
      let _ = Io.writeErrorLine(problem.message)
      1
    }
  }
}
```

The program is started with `pudu run share.pudu /abs/state /abs/movie.mp4`. The second complete program downloads a link instead. `PudnSdk.fetch` adds the link, waits up to the given number of milliseconds for the object to complete, and returns the finished object, from which the program reports the saved path.

```pudu
module FetchFile

import Std.Env as Env
import Std.Io as Io
import PudnSdk
import PudnSdk.Problem {SdkError}
import PudnSdk.Session as Session

const WAIT_MILLIS: Int = 600000

fn fetchOne(home: Str, link: Str) -> Result[Str, SdkError] {
  let session = PudnSdk.open(home)?
  let fetched = PudnSdk.fetch(&session, link, WAIT_MILLIS)
  Session.close(&session)

  let info = fetched?

  Ok(info.path)
}

fn main() -> Int {
  let (Some(home), Some(link)) = (Env.at(0), Env.at(1)) else {
    let _ = Io.writeErrorLine("usage: FetchFile <absolute folder for the session> <pudn link>")
    return 2
  }

  match fetchOne(home, link) {
    case Ok(path) => {
      let _ = Io.writeLine("saved to " + path)
      0
    }
    case Err(problem) => {
      let _ = Io.writeErrorLine(problem.message)
      1
    }
  }
}
```

`PudnSdk.open(home)` opens a session under an absolute folder, and `PudnSdk.Session.open(options)` accepts a full options record with the folders, the ports, the reach, the advertised address, the relay, and the directory entry points. A port of 0 asks for a free port. The remaining calls of `PudnSdk.Session` are listed in the [API reference](../reference.md).

Each session must be closed exactly once with `Session.close`, and the session must not be used after that call. Two sessions may not use the same state folder, and the second one fails with `InUse`. Paths and folders must be absolute. Text passed to a call must not contain a NUL character, because such text is refused with `InvalidInput`.

Every call returns a `Result` whose error is an `SdkError`, a record with a `reason` that a program can act on and a `message` that it can show. The reasons are listed below. A program that must distinguish one reason from another matches on `problem.reason` after the call fails, and the other cases are left to the message.

| Reason | Meaning |
| --- | --- |
| `InvalidInput` | An argument is not valid |
| `FileProblem` | A file could not be read or written |
| `Damaged` | Data did not pass its check |
| `NoPeer` | A network problem, or no peer was found |
| `OutOfMemory` | The engine ran out of memory |
| `Cancelled` | The work was cancelled |
| `NotFound` | No object has that id |
| `InUse` | Another session holds the state folder |
| `Full` | A limit was reached |
| `Stopped` | The object stopped with an error |
| `TimedOut` | The wait ran out of time |
| `NoEngine` | The engine library was not found |
| `NoSession` | There is no session |
| `Unreadable` | The engine sent something the SDK could not read |
| `Unknown` | Any other failure |
