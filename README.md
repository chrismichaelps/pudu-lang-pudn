![PUDN: share a file with a link, play it while it arrives](website/template/public/banner.png)

# Pudu Data Network (PUDN)

PUDN is a peer-to-peer protocol for sharing files by link. A link pins the exact content through the root of a SHA-256 Merkle tree, so a receiver verifies every block no matter which peer sent it. Peers exchange blocks over encrypted connections and may fetch from several sources at once. A reader can open or play a file while it is still arriving. Peers that cannot reach each other directly meet through a relay, which carries only encrypted traffic. This repository holds the reference implementation.

## Status

PUDN is under active development, and its interfaces are not frozen. The test suite runs on macOS and Linux. Windows is not supported. The protocol has been measured on simulated networks. It has not yet been validated between independent networks on the public internet, and no outside security auditor has reviewed it. This software should be treated as research software.

## Organization

The protocol is written in Pudu. Hashing, networking, and media handling run in C11 for speed. The table maps each part of the repository to its purpose.

| Component | Location | Purpose |
|---|---|---|
| Protocol core | [packages/core](packages/core) | Block verification, signed manifests, descriptors, and scheduling |
| Player engine | [packages/player](packages/player) | Media and file probing, subtitles, and range streaming |
| SDK | [packages/sdk](packages/sdk/README.md) | Pudu package over a native C engine, the `pudn` command, and a JavaScript package |
| Desktop application | [packages/desktop](packages/desktop/README.md) | Library, downloads, and playback built on the SDK |
| Developer tools | [packages/devtools](packages/devtools/README.md) | Browser extension that shows the objects, peers, blocks and timings of a page |
| Laboratory | [packages/lab](packages/lab/README.md) | Simulation and security laboratory (`pssl`) for the peer protocol and sending |
| Conformance vectors | [packages/conformance](packages/conformance/README.md) | Test vectors and an independent Python peer |
| Website | [website](website) | Source of the project website |
| Design records | [wiki](wiki/00-INDEX.md) | Architectural records and module specifications |

## Building

Building requires a C11 compiler, Bash, and Pudu 0.1.6 or newer. The JavaScript package requires Node.js 22. The desktop application is packaged on macOS only. Run the following commands from the repository root.

```bash
bash packages/core/native/pudn_accel/build.sh
bash packages/player/native/pudn_player/build.sh
bash packages/sdk/native/pudn_sdk/build.sh
```

The last command produces the engine library and the `pudn` command inside `packages/sdk/native/pudn_sdk`. The desktop application is built separately with the following command.

```bash
bash packages/desktop/bundle.sh
```

This writes `packages/desktop/dist/macos/PUDN.app` and a disk image in the same folder.

## Local experiment

The following experiment shares a file from one computer and fetches it on another in the same network. The first command runs where the file is stored, and it prints a link. The link remains available while the sharing session stays open. The second command runs on another computer, with the link as its argument, and it downloads the content into the named folder while verifying every block against the link.

```bash
packages/sdk/native/pudn_sdk/pudn share <file>
packages/sdk/native/pudn_sdk/pudn get "<link>" --to <folder>
```

The programming interfaces, commands, and limits of the SDK are described in [packages/sdk/README.md](packages/sdk/README.md).

## Reproducing the tests

Four commands cover the main claims of the implementation. The first command runs the session tests under the undefined behaviour checker. The second exchanges blocks between the SDK and the standalone node. The third checks the engine, the JavaScript SDK, and the Python peer against the published vectors. The fourth measures download times over simulated long and lossy lines, which requires Docker.

```bash
bash packages/sdk/native/pudn_sdk/test/run.sh undefined
bash packages/sdk/native/pudn_sdk/test/interop.sh
bash packages/conformance/run.sh
bash packages/sdk/native/pudn_sdk/bench/distance.sh
```

The full sequence that runs on every change is defined in [.github/workflows/security-ci.yml](.github/workflows/security-ci.yml).

## Contributing

Contributions target the `dev` branch. Please read [CONTRIBUTING.md](CONTRIBUTING.md) before opening a change. Security reports follow [SECURITY.md](SECURITY.md), and participation is governed by [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

## License

[Apache-2.0](LICENSE)
