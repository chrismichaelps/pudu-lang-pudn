# PUDN SDK

Share files and folders, download `pudn://` links, and play media while it downloads. The Pudu package `PudnSdk` runs the native engine inside your Pudu program, so you write only Pudu. There is no separate `pudn` process and no HTTP between your program and the engine.

- [`src/`](src/PudnSdk.pudu): the Pudu package. `PudnSdk` opens sessions; `PudnSdk.Session` has every call; `PudnSdk.Relay` runs a meeting point; `PudnSdk.Client` attaches to a running `pudn` session (see below).
- [`native/pudn_sdk/`](native/pudn_sdk/): `libpudn_sdk` (C, ABI 11, header [`include/pudn_sdk.h`](native/pudn_sdk/include/pudn_sdk.h)) that the Pudu package calls, and the `pudn` command.
- [`js/`](js/README.md): `@chrismichaelps/pudn`, a JavaScript package with no dependencies.

## Pudu

Each session needs its own state folder. Paths and folders must be absolute. A shared link works only while its session is open.

```pudu
import Std.Env as Env
import Std.Io as Io
import PudnSdk
import PudnSdk.Problem {SdkError}
import PudnSdk.Session as Session

fn serve(session: &Session.Session, path: Str) -> Result[(), SdkError] {
  let shared = PudnSdk.share(session, path, 600000)?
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

The full example is in [`examples/ShareAndPlay.pudu`](examples/ShareAndPlay.pudu). Downloading and reading while it arrives is in [`examples/ReadWhileDownloading.pudu`](examples/ReadWhileDownloading.pudu).

### Calls

- `PudnSdk.open(home)` opens a session that keeps its state and downloads under the absolute folder `home`. `PudnSdk.Session.open(options)` takes full options: folders, ports (0 picks a free one), reach, advertise address, relay (one to four, separated by commas), and directory entry points.
- `PudnSdk.share(session, path, millis)` shares a file or folder and waits up to `millis` for it to finish. The result's `link` works while the session is open.
- `PudnSdk.fetch(session, link, millis)` downloads a `pudn://` link and waits for it to finish.
- `PudnSdk.Session` has every call: `open`, `close`, `share`, `addLink`, `addDescriptor`, `list`, `get`, `files`, `descriptor`, `read`, `pause`, `resume`, `select`, `addPeer`, `addSource`, `remove`, `setLimits`, `awaitReady`, `awaitDone`, `peerPort`, `gatewayPort`, `network`, and `activity`.
- `PudnSdk.Session.activity(session, since, epoch)` returns a JSON text, as `Result[Str, SdkError]`, of what the engine did after report `since`. A program begins with `0` and an empty epoch, then passes back the `last` and `epoch` of each answer. `fresh` true replaces everything told before, and `more` true means that further reports wait. The engine keeps the last 16384 reports in memory only and adds older ones to sums, so totals stay right. The answer names peers and files, so a program must show it only to the person whose session it is. The C function is `pudn_session_activity_json`, and the engine interface is ABI 6.
- `PudnSdk.Session.changes(session, since, epoch)` returns the changes of the session after report `since` as `Result[Changes, SdkError]`, and `changesText` returns the same answer as JSON text. It answers with `at`, `epoch`, `fresh`, `more`, `removed`, and `objects`, and it names at most 500 objects in one answer. A program begins with `0` and an empty epoch, passes back `at` and `epoch` from each answer, and asks again while `more` is true. `fresh` true means that the answer begins anew, and what was known before must be forgotten. The C function is `pudn_session_changes_json`. `ObjectInfo.number` gives the order in which the session took its objects up. New and paused objects are kept in the state file `added.jsonl` until the next whole save of `session.json`.
- `PudnSdk.Relay.open(port, reach, &directory)`, `port`, and `close`. `PudnSdk.Reach` (`Announced`, `Quiet`, `ThisMachine`) sets how far a session or relay reaches. The function `secure` in `src/PudnSdk/Relay.pudu` gives a relay its certificate and key, as PEM files, on Linux. The command `relay` takes the same files as `--certificate` and `--key`. `Relay.limit(relay, total, each, connections)` sets the rate and connection limits, `Relay.status(relay)` returns `Model.RelayStatus`, and `Relay.drain(relay, millis)` stops a relay gracefully, letting open transfers finish within the time given.
- Errors are `SdkError = { reason: Problem.Reason, message }` in `PudnSdk.Problem`. Share and fetch options and their defaults are in `PudnSdk.Model`.

Rules:

- Close each session once with `Session.close`. Do not use a session after close: the program stops.
- Two sessions cannot use the same state folder. The second one fails with `InUse`.

### Finding peers

The directory lets a session find peers for a link that carries only its ids. It runs over UDP on the same port number as the peer port. A session needs at least one entry point to join: any relay, or another session's address. Set it with `directory` in the session options, `--directory HOST:PORT` on the command line, or `PUDN_DIRECTORY`. Good nodes are saved in the state folder (`directory` file), so later starts need no entry point.

- Records expire after 30 minutes and are renewed every 10. Names are never published. An announcer can register only its own address.
- Records are not signed. Downloaded content is always verified against the link.
- `Quiet` and local-only sessions never use the directory.
- An open session with no advertised address asks the home router to open the peer port, and closes it again at the end.

`PudnSdk.Session.network()` and the gateway's `/status` `network` field report the directory's node count, whether the router port is open, and the address.

### Attaching to a running session

`PudnSdk.Client` attaches to a `pudn` session that is already running, through its local gateway. Use it only when several programs must share one session. `PudnSdk.Client.connect(command)` uses the running session, or starts `command` when none is running. Pass `Client.DEFAULT_COMMAND` (`pudn`) or a path to the program.

### Use the package from another project

In the project's `pudu.toml`, add:

```toml
[dependencies]
pudn = { path = "<checkout>/packages/sdk/src" }
```

Then run `pudu install`. The path must end in `src`; the package folder itself does not work.

### Install the engine

```bash
PREFIX=<folder> bash packages/sdk/native/pudn_sdk/build.sh
```

This puts the library in `<folder>/lib`, the header in `<folder>/include`, and `pudn` in `<folder>/bin`. The program finds the library by the name `pudn_sdk` through the system loader:

- macOS: `export DYLD_LIBRARY_PATH=<folder>/lib`
- Linux: `export LD_LIBRARY_PATH=<folder>/lib`, or install to a folder the loader already searches.

If the library is missing, `PudnSdk.open`, `Session.open`, and `Relay.open` return `Err` with reason `Problem.NoEngine`. The program does not stop.

Run with either:

```bash
pudu run app.pudu
pudu build app.pudu --native -o app
```

### Package tests

These need Pudu, so CI does not run them. CI covers the C side.

```bash
cd packages/sdk && DYLD_LIBRARY_PATH=$PWD/native/pudn_sdk pudu test test
```

The package is not published to a registry.

## C

The Pudu package calls the flat forms in `pudn_sdk.h`: scalar, text, and handle arguments only. Build and install with `build.sh` as above. Link the library with `-lm -pthread`. Error codes map to text with `pudn_sdk_error_text()`. The full set of calls is declared in the header.

## JavaScript

```js
import { connect } from '@chrismichaelps/pudn/node';

const client = await connect();
const object = await client.share('/abs/path/file.mp4');
await object.done();
console.log(object.link);
client.close();
```

See [`js/README.md`](js/README.md).

## Command line

Build with `bash packages/sdk/native/pudn_sdk/build.sh`, then add the built `pudn` to `PATH` for this shell, from the repository root:

```bash
export PATH="$PWD/packages/sdk/native/pudn_sdk:$PATH"
```

| Command | Purpose |
| --- | --- |
| `share <file-or-folder> [--name N] [--sign] [--web URL]` | Share it and print its link; `--web` adds a web address that keeps the same files |
| `get <link\|file.pudn> [--to DIR] [--files 0,2] [--detach]` | Download, then keep seeding |
| `play <link\|file.pudn\|id> [--print]` | Watch while it downloads |
| `list [--json]` | Show every object |
| `info <id>` | Show one object as JSON |
| `files <id>` | Show its files as JSON |
| `select <id> [--files 0,2]` | Choose files; none means all |
| `pause <id>` / `resume <id>` | Stop transferring, or continue after a pause or error |
| `remove <id> [--delete]` | Forget it; `--delete` also deletes a finished download |
| `limit [--down BYTES] [--up BYTES]` | Cap speed per second; no value means no cap |
| `create <file-or-folder> [-o out.pudn] [--sign]` | Write a descriptor without sharing |
| `verify <file.pudn> <file-or-folder>` | Check files against a descriptor |
| `daemon [--relay H:P,...] [--advertise H:P] [--directory H:P,...] [--no-discovery]` | Run the session in the foreground |
| `stop` | Stop the background session |
| `relay [--port N] [--certificate F --key F] [--rate BYTES] [--rate-per-host BYTES] [--connections-per-host N] [--drain SECONDS] [--status-port N] [--directory H:P,...] [--no-discovery]` | Run a meeting point for peers behind NAT, and a directory entry point |

A background session starts when a command needs one. Its state is kept in `$PUDN_HOME` (default `~/.pudn`).

```bash
pudn share ./movie.mp4                       # prints a pudn:// link
pudn get "pudn://v1/..." --to ~/Videos       # download, then keep seeding
pudn play "pudn://v1/..."                    # watch while it downloads
```

Environment variables: `PUDN_HOME`, `PUDN_DOWNLOADS` (default download folder), `PUDN_LOCAL_ONLY=1`, `PUDN_NO_DISCOVERY=1`, `PUDN_ADVERTISE` (`host:port` to put in links), `PUDN_RELAY` (up to four `host:port` values of relays, separated by commas), and `PUDN_DIRECTORY` (comma-separated `host:port` entry points).

Default ports: peers 47700, gateway 47780 (loopback), relay 47790.

## Sending and circles

Sending moves files from one device to another, in either direction, through a code, a link, a contact, or a circle of devices. The sending rules are fixed by the sending group of `packages/conformance/vectors.json`, described in `packages/conformance/SPECIFICATION.md`.

A circle is opened by one device and joined by the others with its code or link. Each device is listed with its kind and name, and the list follows the devices that come and go. Anything sent to a device of the circle goes from device to device and does not pass through the device that keeps the circle.

In Pudu, `Session.gather` opens a circle and `Session.join` joins one by its code or link. `Session.hand` sends a gift to one device by its identifier, and `Session.sendTo` sends to a list of contacts. The module `PudnSdk.Sending` provides `Sending.always` for terms that take any number of times, `devicesOf` and `kindOf` to read the devices of a board, and the action `Describe` for the kind of a device. The client in `PudnSdk.Client` has the same calls.

In JavaScript, `openCircle` and `joinCircle` are exported by the page and computer entries of the package. A `Circle` emits `change` when a device comes or goes, `guest` when one of them sends, and `end` when the circle is over. `circle.send(device, gifts)` sends to a device, and `circle.close()` ends it. The session of the package has the same operations as `client.sending.circle` and `client.sending.sendTo`. The function `qrPath` produces the picture of a link for a screen.

On the command line, `pudn circle [CODE|LINK] [--to DIR] [--yes] [--detach]` opens a circle, or joins the one of a code or link, and stays in it. `pudn send ... --to DEVICE` sends to a device by its identifier or name. `pudn drops [ID|CODE] [--close] [--json]` lists what is open to others, or closes it. `pudn receive ... --box` stays open and takes from every sender that comes.

The examples `packages/sdk/js/examples/devices/` and `packages/sdk/js/examples/send.html` run in any browser. Serve the folder `packages/sdk/js` with a local server, then open the page with the address of a relay as its parameter, for example `examples/devices/index.html?relay=192.0.2.7:47790`. A relay may be given as a host and port or as a web address. The page takes part only while it is open, and a photograph taken on a phone keeps its location data unless the phone's picker removes it.

A drop is found by its identifier, or by its code in any writing: with or without dashes, in lower case, or as a link. The same forms are accepted by `pudn drops` with or without `--close`.

When several devices of a circle share a name, each of them carries a mark, which is the first four characters of its identifier in capitals. The mark is the same on every screen. It helps to choose a device and proves nothing about identity; only the six check digits do. The command line shows such a device as its name and mark, for example `iPhone 9AE0`, lists the candidates when a name is ambiguous, and accepts `--to "iPhone 9AE0"`. In JSON, a device carries `mark` and a circle carries `selfMark`, and both are absent when the name is unique. In Pudu these are `Device.mark` and `Drop.selfMark`; in JavaScript they are `Device.mark` and `Circle.mark`, empty when unique.

A circle also counts the devices that are present but to which nothing leads from here. The count is `unreachable` in JSON, `Drop.unreachable` in Pudu, and `Circle.unreachable` in JavaScript. A session counts a device in this way only when it holds no allowed address of that device, no relay of its own, and no discovery on the local network. A web page needs a shared relay to reach any device. A keeper that shares no relay with a member sends that member only the number of such devices. The JavaScript keeper sends that number. The native keeper now sends the number. The command line and the example page say so, rather than showing an empty circle.

The JavaScript function `removeLocation(blob)` in the format module returns a photograph or a film without the place where it was taken. It reads JPEG, HEIC, AVIF, TIFF, PNG, WebP, MP4, and QuickTime, and it keeps the size, the orientation, and everything else. It removes the place from the camera tags, from the same facts written as text, and from the location boxes of a film, including the film inside a photograph where one exists. It looks through at most 256 MiB of each part it examines, which is a whole photograph or the describing part of a film. It returns null when it has read what it can check and found no place. It throws a PudnFormatError for other formats, for parts above the limit, for broken files, and for a PNG with compressed text. It also throws for a film with a track that is known to record positions. Subtitle tracks and tracks of an unknown kind are not recognised as places, so null is no proof for such a film. The example page in `examples/devices` calls the function for the chosen files. It tells how many of them name the place where they were taken, and it leaves the place out unless the person unticks the box. It also says when a chosen file could not be checked, and it waits for another tap before anything is sent.

The engine leaves the place out as well, so the command line and the desktop application do not depend on the page. The engine finds the place in the same formats, the file on disk never changes, and a list of changed bytes at `descriptors/<id>.edits` in the state folder is laid over the file on each read. If that list is lost, the block digests do not match and nothing is served. The option `location` of the engine (`pudn_add_options.location`, ABI 8) takes `PUDN_LOCATION_KEEP` (the default), `PUDN_LOCATION_REMOVE`, which stops the object with an error at a file that cannot be checked, or `PUDN_LOCATION_TRY`, which shares such a file and counts it. `pudn_object_info` reports `cleaned_files` and `unchecked_files`. The HTTP routes `POST /objects` and the drop requests accept `"location": "keep"`, `"remove"`, or `"try"`, and objects report `location`, `cleanedFiles`, and `uncheckedFiles`. In Pudu, `ShareOptions.location` and `Sending.Gift.location` take a `Location` value (`KeepLocation`, `LeaveOut`, or `LeaveOutIfKnown`, with `KeepLocation` as the default), and `ObjectInfo` carries `cleanedFiles` and `uncheckedFiles`. In JavaScript, the session client takes `location` as `'keep'`, `'leave-out'`, or `'leave-out-if-known'` in `share()` and in the sending options with `give`, with `'keep'` as the default; any other value throws a `TypeError`.

On the command line, `pudn send` leaves the place out by default and reports how many files it changed. For a file that cannot be checked, it names the file and asks; the option `--yes` does not answer that question, and without a yes nothing is sent. The option `--keep-place` sends the files as they are. `pudn share` and `pudn create` keep every byte. When a send needs to leave places out and the daemon that runs is older than the command, the command refuses and advises running `pudn stop` first.

Some files cannot be checked. These are GIF, WebM, Matroska, AVI, and other pictures and films that are not in the list above. A film with a recorded track of positions (telemetry) cannot be checked either. Subtitle tracks and unknown metadata tracks inside a film are not recognised as places. In JavaScript, `removeLocation` also blanks the PNG text entries named `exif:GPS...`, and it throws for a PNG with packed profiles, a PNG that is cut or has bytes after its end, and a film with a track that records positions.

Trust: encryption end to end protects what is sent against the relay and against anybody outside the circle. It does not protect against the members. The keeper hands out the addresses, and every member learns them, so the devices of a circle must trust each other. A dishonest keeper or member could wait in the place of another device, and only comparing the six check digits on the two screens reveals it. A circle is therefore for one's own devices and for people one trusts; for strangers, a single code is the right tool.

Limits: whoever has the link of a circle sees its devices and can send to them. The keeper can remove one device. The circle then has a new link, and a leaked old link admits nobody. A member who was away must be given the new link. The list of devices lasts only while the keeper is present, and it returns with the keeper, so a computer that is always on is the best keeper. Names are chosen by each device, so the check digits are what shows who is present. Circles and sending have been tested on one computer with a local relay, with the engine, the pages, and a simulated phone. They have not been tested on real phones or across real networks.

## Managing downloads

The engine interface is ABI 11, which adds the start mode `pudn_add_start` and the state `PUDN_STATE_MOVING`, the state of an object whose files are on the way to another folder. An object can be added to start at once, or to wait, through `pudn_add_start`. The management actions are `limits`, `goal`, `rank`, `turn`, `hurry`, `check`, `move`, `label`, and `queue`. Each action is sent to the gateway as `POST /v1/manage/<action>`, with the object given as `"object"` in the body, and `GET /v1/objects/<id>/details` returns the sources and the block map of an object. A speed limit below the smallest usable value is raised to that value. The details of an object also name the folder where its files are or will be. A download that waits for a choice keeps that wait and the chosen files over a restart, and it counts nothing as present until it begins. The Pudu module `PudnSdk.Managing` gives the start modes and the decisions, and the functions `addLinkAs` and `addDescriptorAs` add an object in a start mode, while `Client.manage`, `setQueue`, `setUsualGoal`, and `details` send the actions. The command line gives the same actions as `pudn limit`, `pudn priority`, `pudn turn`, `pudn start`, `pudn queue`, `pudn goal`, `pudn check`, `pudn move`, `pudn label`, and `pudn details`, and `pudn get --hold` adds an object that waits. The JavaScript client gives the same actions on an object, with `setQueue` and `setUsualGoal` on the client.

## Channels

A channel is a link that stays the same while what it leads to changes. The owner publishes an object under a channel, and a follower learns each new notice that the owner or any other holder passes on. The name of a channel is a public key, and the owner signs each notice with the matching secret key, which is kept in `channels.json` (mode 0600) in the state folder and is never shown in listings. A channel link has the form `pudn://channel/v1/<key>` with the parameters `at`, `name`, `relay`, and `peer`, where `at` is the newest number known when the link was made. A follower refuses a notice with a lower number.

A notice may be current, withdrawn, or ended. A current notice names and describes an object and expires after at most 366 days. A withdrawn notice takes the object back, and an ended notice closes the channel for good. The owner's word lasts 30 days unless told otherwise. A withdrawal or an end pauses the object that the channel brought into the session before the call returns, but files stay on disk. The rules, the order of notices, and the limits are given in the conformance specification, in the section Channels.

On the command line, `pudn publish` makes a channel and `pudn follow` joins one. `pudn channels` lists channels, and it can fetch, withdraw, end, forget, or restore a key. Forgetting a channel of one's own that has not ended is refused, because its key would be lost, unless the request carries `loseKey` set to true, which the command does when `--yes` is given. Ending a channel on the command line also needs `--yes`. Through Pudu, the module `PudnSdk.Channels` provides the types `Channel`, `Standing`, `Edition`, `Wants`, and `Step`, and `Session` and `Client` provide `channels`, `onChannel`, `channelSecret`, and `forgetChannel`. In JavaScript, `client.channels` offers the same actions, and `readChannel(link, { seen, seconds, signal })` reads a channel without a session. Passing back `seen` protects the reader from being shown an older notice than that one, and the function asks two holders at each relay.

| Command | Purpose |
| --- | --- |
| `pudn publish <file-or-folder> --name CHANNEL [--keep-place]` | publishes an object under a channel, and by default leaves the place out of photographs and films |
| `pudn follow <link> [--to DIR] [--ask]` | follows a channel and takes what it names |
| `pudn channels [NAME\|KEY] [--fetch] [--withdraw] [--secret] [--end] [--forget] [--yes] [--restore] [--json]` | lists channels, or acts on one; `--restore` reads a kept key from standard input |

The engine provides `pudn_session_channel(session, action, request, &out)` with the actions `open`, `publish`, `withdraw`, `end`, `secret`, `follow`, `change`, `fetch`, `check`, and `forget`, and `pudn_session_channels_json` lists them. Under `/v1` the gateway answers `GET /v1/channels` and `POST /v1/channels/{action}`, and the event feed carries the feed name `channels`.

## Gateway

The `pudn` session serves HTTP on `127.0.0.1` at the gateway port. Routes are defined in [`native/pudn_sdk/src/gateway.c`](native/pudn_sdk/src/gateway.c). The Pudu package does not use the gateway; only `PudnSdk.Client` and the command line do.

- Under `/v1`, every request needs `Authorization: Bearer <token>`. The token is in the state folder. The gateway checks `Host` and `Origin`, and answers only local origins.
  - `GET /v1/status` (includes `network`, and `engine`, the ABI number reported by `pudn_session_status_json`), `GET /v1/channels`, `POST /v1/channels/{action}` (see Channels), `GET` and `POST /v1/objects`, `GET /v1/events`, `POST /v1/limits`, `POST /v1/shutdown`
  - `GET` and `DELETE /v1/objects/{id}`, `GET /v1/objects/{id}/files`, `GET /v1/objects/{id}/descriptor`, `POST /v1/objects/{id}/pause`, `POST /v1/objects/{id}/resume`, `POST /v1/objects/{id}/peers`, `POST /v1/objects/{id}/sources` (body `{"web":"URL"}`), `POST /v1/objects/{id}/select`
- `/stream/<token>/<id>/<file path>` needs no header and supports HTTP ranges. Media players can use it directly. Both HTTP servers open only video, audio, images except SVG, PDF, plain text, WebVTT, and JSON in place; every other published type is sent as a download, and every file except PDF carries a Content-Security-Policy sandbox header.

### Drops and events

Under `/v1`, the session answers `GET /drops` with the drops, their guests, and every contact, as `pudn_session_drops_json` produces them. `POST /drops/{action}` carries out one action on a drop, where the action is `send`, `close`, `contact`, or `forget`, and the body is the request of that action, as `pudn_session_drop` reads it. Every drops route needs the bearer token, and a method other than the one named is refused with 405. Both routes are in `gateway.c`, and the actions are declared in `pudn_sdk.h`.

The event stream at `GET /events` names each feed. A change of the objects is sent as the event `objects`, and a change of the drops as the event `drops`, whose data is the JSON of `pudn_session_drops_json`. The routes and the event are served by `gateway.c`, and the content is produced by `drop.c`.

`pudn send --to` reads its words in a fixed order. A code is read as a code and an identifier as an identifier before any name is tried. A name counts only when exactly one device or contact has it. When several share it, the command refuses and asks for the identifier, so that a device of a circle cannot take the place of a contact by taking its name.

## Tests

```bash
bash packages/sdk/native/pudn_sdk/test/run.sh undefined     # also: address, thread, memory
bash packages/sdk/native/pudn_sdk/test/interop.sh           # SDK and pudn_node, both directions
cd packages/sdk/js && npm test
cd packages/sdk && DYLD_LIBRARY_PATH=$PWD/native/pudn_sdk pudu test test
```

On macOS, `run.sh` first tries the default compiler. If that compiler cannot start the address or thread check, it uses the Command Line Tools compiler. `run.sh` exits with 77 when no installed compiler can run that check. CI runs the address and thread checks on Linux. The Pudu tests are not run by CI. On Linux arm64 with gcc 15, the engine, player, SDK, security lab, and the SDK and standalone node exchange test pass.

## Limits

- No public entry point or relay is run by the project. Someone must run one for strangers to meet.
- No hole punching. Peers behind NAT need a relay, or the router port an open session opens for itself.
- The directory and router port are tested on one machine with simulated routers, not across the real internet.
- Peers are not identity-checked. Content is: every block is hash-checked.
- A shared link works only while its session is open.
- Paths must be absolute. Each session needs its own state folder.
- The browser page must be served from this computer or localhost, and both browsers must reach the same gateway.
- Browser and native sessions do not transfer to each other directly.
- `pudn_node` holds one object per process.
- Listeners are IPv4.

## Web addresses

A link may carry up to 4 `web` parameters. The Pudu call `Session.addSource(session, id, address)`, the `Client.addSource` call, the C function `pudn_session_add_source` (interface version 3), and the command `pudn share PATH --web URL` add one. The address must be http or https, at most 255 bytes, without a user name or fragment. The server must answer byte ranges, except when a whole file is requested. Every block and the descriptor are checked against the link. The engine refuses servers on this machine or a private network unless the session is local only. A server that sends nothing for 4 seconds is asked again on a new line, up to three times, with the wait doubled each time. A reader that jumps elsewhere leaves the request it is running when the block it wants lies outside the run, or more than 256 KiB ahead of it. A faster source also asks for blocks that a slower source has held for 2 seconds, when they lie just ahead of a reader.

## JavaScript peers

The entry point `@chrismichaelps/pudn/peer` offers `openLink` and `shareObject`, and it needs no session. The sources are in `js/src`, split into `format`, `content`, `session`, and `peer` folders. The function `autoBlockSize` is in `js/src/format/descriptor/blocks.js`.

## Tests of the protocol

The folder `packages/conformance` holds `vectors.json`, the script `vectors.py` that derives the vectors from the rules, the independent Python peer `peer.py`, `check_engine.c`, and `run.sh`. The engine, the JavaScript SDK, and the Python peer are held to the vectors and exchange objects. The continuous integration runs this suite.

## Benchmark

`native/pudn_sdk/bench/distance.sh` times downloads over long and lossy lines, beside plain HTTP on the same line. It runs `native/pudn_sdk/bench/distance.py` in a throwaway Linux container, so it needs Docker and can run on any system that has it. Its options are passed on to `distance.py`. `--lines` takes a comma-separated list of lines, each given as its round trip in milliseconds, optionally followed by a colon and its loss in percent; the default is `0,50,150,300,1000,150:0.1`. `--rounds` sets how many times each transfer is timed, and the default is 3. `--megabytes` sets the size of the large file, with a default of 16. `--megabits` sets the speed of each line, with a default of 100. `--json` prints the results as JSON instead of a table.

```bash
bash native/pudn_sdk/bench/distance.sh --lines 0,300:0.5 --rounds 5
```

The first table gives the median seconds of three runs on one computer on 2026-12-29, over a simulated line of 100 Mbit/s. Small is 40 kB and large is 16 MiB. Plain HTTP is faster at the start, because a session needs more round trips.

| Round trip | Loss | Small HTTP | Small direct | Small relay | Large HTTP | Large ranges | Large direct | Large relay |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 ms | 0% | 0.01 | 0.02 | 0.07 | 1.41 | 1.41 | 1.64 | 1.62 |
| 50 ms | 0% | 0.16 | 0.27 | 0.35 | 1.75 | 1.63 | 2.10 | 2.09 |
| 150 ms | 0% | 0.46 | 0.79 | 0.93 | 2.61 | 2.69 | 3.20 | 3.47 |
| 300 ms | 0% | 0.91 | 1.52 | 1.84 | 4.44 | 5.07 | 5.08 | 5.70 |
| 1000 ms | 0% | 3.03 | 5.05 | 6.04 | 13.50 | 14.32 | 15.57 | 18.29 |

The second benchmark, `native/pudn_sdk/bench/sources.py`, measures how a download improves with more sources. It runs from the package folder with `BENCH=sources bash native/pudn_sdk/bench/distance.sh`, needs Docker, and takes about two and a half minutes. The table gives the median seconds of three runs for a 16 MiB file. Every source is limited to 10 Mbit/s of upload, the round trip is 40 ms, and the network is simulated on one computer.

| Setup | Seconds |
| --- | --- |
| HTTP from one server | 14.22 |
| PUDN from 1 source | 14.67 |
| PUDN from 2 sources | 7.69 |
| PUDN from 4 sources | 4.25 |
| PUDN from 8 sources | 2.58 |
| PUDN from 16 sources | 1.62 |
| PUDN from 4 sources, one of them at a tenth of the speed | 6.12 |
| PUDN from 1 source at a tenth of the speed and 1 whole source | 14.23 |

For one source PUDN is slightly slower than HTTP. With eight people downloading at once from one origin, HTTP took 127.5 seconds, with the origin sending 8.19 copies of the file. PUDN took 24.5 seconds, with the origin sending 1.76 copies.
