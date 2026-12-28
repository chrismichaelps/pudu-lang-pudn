# pudu-lang-pudn

Reference workspace for the Pudu Data Network (PUDN) protocol, native C11 streaming player engine, and browser instant-sharing application.

The repository is structured as a Pudu workspace (`pudu.toml`) containing four packages:

- [`packages/core`](packages/core/pudu.toml) (`@chrismichaelps/pudu-lang-pudn/core`, root `Pudn`) — content-addressed block verification over domain-separated SHA-256 Merkle trees, canonical signed manifests and `.pudn` descriptors, `pudn://` content-pinned URIs, multi-source scheduling, progressive range streaming, delay-tolerant store-carry-forward bundles, causal event feeds with CRDT convergence, tenant-scoped policy enforcement, and the C11 native accelerator ([`packages/core/native/pudn_accel/`](packages/core/native/pudn_accel/)).
- [`packages/player`](packages/player/pudu.toml) (`@chrismichaelps/pudu-lang-pudn/player`, root `PudnPlayer`) — format-agnostic C11 verified media and file player engine ([`packages/player/native/pudn_player/`](packages/player/native/pudn_player/)) providing multi-container probing (MP4/MOV, WebM, MKV, MP3, FLAC, Ogg, WAV, PNG/JPEG/WebP/GIF, PDF, and arbitrary binary), on-the-fly `.srt` to WebVTT subtitle conversion, RFC 9110 HTTP/1.1 `206 Partial Content` Range streaming with external player and LAN casting bind support, and POSIX TCP binary peer block exchange.
- [`packages/web`](packages/web/pudu.toml) (`@chrismichaelps/pudu-lang-pudn/web`, root `PudnWeb`) — browser instant-sharing and streaming application ([`packages/web/public/index.html`](packages/web/public/index.html)), WebRTC DataChannel peer-to-peer block exchange ([`packages/web/public/p2p.js`](packages/web/public/p2p.js)), Service Worker HTTP Range proxy ([`packages/web/public/sw.js`](packages/web/public/sw.js)), and WebAssembly build pipeline for `libpudn_accel` ([`packages/web/wasm/build_wasm.sh`](packages/web/wasm/build_wasm.sh)).
- [`packages/desktop`](packages/desktop/pudu.toml) (`@chrismichaelps/pudu-lang-pudn/desktop`, root `PudnDesktop`) — lightweight native macOS Cocoa + `WKWebView` desktop application ([`packages/desktop/native/macos/`](packages/desktop/native/macos/)) embedding `libpudn_player` in-process with drag-and-drop file/folder streaming, `pudn://` URL scheme registration, and `.pudn` file association.

The workspace is under active development; interfaces are not yet frozen. Architectural records and module specifications are maintained in [`wiki/`](wiki/00-INDEX.md).

## Native libraries and player server

Build both the C11 protocol accelerator and the universal C11 player engine:

```bash
bash packages/core/native/pudn_accel/build.sh
bash packages/player/native/pudn_player/build.sh
bash packages/desktop/native/macos/build_app.sh
```

Publish and stream any local file or directory with verified HTTP `206 Partial Content` streaming, optional `.srt`/`.vtt` subtitles, LAN multicast announcement, and `--lan` bind:

```bash
./packages/player/native/pudn_player/pudn_player <file-or-dir> --publish <out.pudn> [--sub <subs.srt|vtt>] [--port 8765] [--lan] [--announce]
```

## Verification

```bash
(cd packages/core && pudu check $(find src test tools examples -name '*.pudu') && pudu fmt --check src test tools examples && pudu lint src test tools examples && pudu run tools/Dag.pudu check && pudu test tools/DagTest.pudu && pudu test test)
(cd packages/player && pudu check $(find src test -name '*.pudu') && pudu fmt --check src test && pudu lint src test && pudu test test)
(cd packages/web && pudu check $(find src test -name '*.pudu') && pudu fmt --check src test && pudu lint src test && pudu test test)
```

Contributions target `dev`. See [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md), and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

## License

[Apache-2.0](LICENSE)
