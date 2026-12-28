# pudu-lang-pudn

Reference workspace for the Pudu Data Network (PUDN) protocol, native C11 streaming player engine, local SDK, and browser instant-sharing application.

The repository is structured as a Pudu workspace (`pudu.toml`) containing five packages:

- [`packages/core`](packages/core/pudu.toml) (`@chrismichaelps/pudu-lang-pudn-core`, root `Pudn`) — content-addressed block verification over domain-separated SHA-256 Merkle trees, canonical signed manifests and `.pudn` descriptors, `pudn://` content-pinned URIs, multi-source scheduling, progressive range streaming, delay-tolerant store-carry-forward bundles, causal event feeds with CRDT convergence, tenant-scoped policy enforcement, and the C11 native accelerator ([`packages/core/native/pudn_accel/`](packages/core/native/pudn_accel/)).
- [`packages/player`](packages/player/pudu.toml) (`@chrismichaelps/pudu-lang-pudn-player`, root `PudnPlayer`) — format-agnostic C11 verified media and file player engine ([`packages/player/native/pudn_player/`](packages/player/native/pudn_player/)) providing multi-container probing (MP4/MOV, WebM, MKV, MP3, FLAC, Ogg, WAV, PNG/JPEG/WebP/GIF, PDF, and arbitrary binary), on-the-fly `.srt` to WebVTT subtitle conversion, RFC 9110 HTTP/1.1 `206 Partial Content` Range streaming with external player and LAN casting bind support, and POSIX TCP binary peer block exchange.
- [`packages/sdk`](packages/sdk/README.md) (`@chrismichaelps/pudu-lang-pudn-sdk`, root `PudnSdk`) — the primary SDK is the Pudu package ([`packages/sdk/src/`](packages/sdk/src/PudnSdk.pudu)), which runs the native engine inside the Pudu program with no separate process. The C library `libpudn_sdk` and the `pudn` command ([`packages/sdk/native/pudn_sdk/`](packages/sdk/native/pudn_sdk/)) and the JavaScript package `@chrismichaelps/pudn` ([`packages/sdk/js/`](packages/sdk/js/README.md)) are secondary.
- [`packages/web`](packages/web/pudu.toml) (`@chrismichaelps/pudu-lang-pudn-web`, root `PudnWeb`) — browser instant-sharing application ([`packages/web/public/index.html`](packages/web/public/index.html)), WebRTC DataChannel block exchange between browsers that meet through the local gateway's `/api/signal` ([`packages/web/public/p2p.js`](packages/web/public/p2p.js)), Service Worker HTTP Range playback ([`packages/web/public/sw.js`](packages/web/public/sw.js)), and WebAssembly build pipeline for `libpudn_accel` ([`packages/web/wasm/build_wasm.sh`](packages/web/wasm/build_wasm.sh)).
- [`packages/desktop`](packages/desktop/README.md) (`@chrismichaelps/pudu-lang-pudn-desktop`, root `PudnDesktop`) — the PUDN desktop app, written in Pudu on `Std.Desktop` over the SDK: a library of shared and downloading items, a player that plays while downloading, and settings. See [`packages/desktop/README.md`](packages/desktop/README.md).

The workspace is under active development; interfaces are not yet frozen. Architectural records and module specifications are maintained in [`wiki/`](wiki/00-INDEX.md).

## Quick start

Use the Pudu SDK from a Pudu program. Install the engine to a folder, then point the system loader at it (`DYLD_LIBRARY_PATH` on macOS, `LD_LIBRARY_PATH` on Linux):

```bash
PREFIX=<folder> bash packages/sdk/native/pudn_sdk/build.sh
export DYLD_LIBRARY_PATH=<folder>/lib
```

```pudu
import Std.Io as Io
import PudnSdk
import PudnSdk.Problem {SdkError}
import PudnSdk.Session as Session

fn share(home: Str, path: Str) -> Result[(), SdkError] {
  let session = PudnSdk.open(home)?
  let shared = PudnSdk.share(&session, path, 600000)

  if let Ok(info) = shared {
    let _ = Io.writeLines(&[info.link, "Press Enter to stop sharing."])
    let _ = readLine()
  }

  Session.close(&session)
  shared?

  Ok(())
}
```

Close each session once with `Session.close`. A shared link works only while its session is open. The full example is in [`packages/sdk/README.md`](packages/sdk/README.md).

Another Pudu project adds the package in its `pudu.toml` with `pudn = { path = "<checkout>/packages/sdk/src" }` under `[dependencies]`, then runs `pudu install`. The path must end in `src`.

The same build also provides the `pudn` command. Build it with the script above, then add it to `PATH` for this shell, run from the repository root:

```bash
export PATH="$PWD/packages/sdk/native/pudn_sdk:$PATH"
```

Share a file or folder. The command starts a background session when none is running and prints a `pudn://` link:

```bash
pudn share ./movie.mp4
```

Download a link, then keep seeding it:

```bash
pudn get "pudn://v1/..." --to ~/Videos
```

Watch a link while it downloads:

```bash
pudn play "pudn://v1/..."
```

See [`packages/sdk/README.md`](packages/sdk/README.md) for the Pudu API, every command, the C and JavaScript APIs, the gateway, and the limits.

## Native libraries and player server

Build the C11 protocol accelerator, the universal C11 player engine, and the older WebView shell:

```bash
bash packages/core/native/pudn_accel/build.sh
bash packages/player/native/pudn_player/build.sh
bash packages/desktop/native/pudn_webview/build.sh
```

The `pudn_webview` build is only for the older WebView shell, which the desktop app does not use. Build the desktop app (macOS only) with:

```bash
bash packages/desktop/bundle.sh
```

It writes `packages/desktop/dist/macos/PUDN.app` and `PUDN-0.1.0.dmg`. See [`packages/desktop/README.md`](packages/desktop/README.md).

Publish and stream any local file or directory with verified HTTP `206 Partial Content` streaming, optional `.srt`/`.vtt` subtitles, LAN multicast announcement, and `--lan` bind:

```bash
./packages/player/native/pudn_player/pudn_player <file-or-dir> --publish <out.pudn> [--sub <subs.srt|vtt>] [--port 8765] [--lan] [--announce]
```

## Verification

```bash
(cd packages/core && pudu check $(find src test tools examples -name '*.pudu') && pudu fmt --check src test tools examples && pudu lint src test tools examples && pudu run tools/Dag.pudu check && pudu test tools/DagTest.pudu && pudu test test)
(cd packages/player && pudu check $(find src test -name '*.pudu') && pudu fmt --check src test && pudu lint src test && pudu test test)
(cd packages/web && pudu check $(find src test -name '*.pudu') && pudu fmt --check src test && pudu lint src test && pudu test test)
bash packages/sdk/native/pudn_sdk/build.sh
(cd packages/sdk && pudu check $(find src test examples -name '*.pudu') && pudu fmt --check src test examples && pudu lint src test examples && DYLD_LIBRARY_PATH=$PWD/native/pudn_sdk pudu test test)
bash packages/sdk/native/pudn_sdk/test/run.sh undefined
bash packages/sdk/native/pudn_sdk/test/interop.sh
(cd packages/sdk/js && npm test)
```

`run.sh` takes one of `undefined`, `address`, `thread`, or `memory`. On macOS, it falls back to the Command Line Tools compiler when the default compiler cannot start the address or thread check. It exits with 77 when no installed compiler can run that check. On Linux, set `LD_LIBRARY_PATH` in place of `DYLD_LIBRARY_PATH` for the SDK package tests.

Contributions target `dev`. See [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md), and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

## License

[Apache-2.0](LICENSE)
