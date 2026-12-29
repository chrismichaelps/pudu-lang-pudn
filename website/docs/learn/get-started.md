---
title: "Get started"
description: "Clone the repository, build the engine and the pudn command, then share and download your first file."
level: "basic"
---

# Get started

This page builds PUDN from source and shares one file between two sessions on one machine. PUDN has no release yet, so no installer exists for the engine. Everything below runs from a checkout of the repository.

## Requirements

The engine builds with a C11 compiler on macOS and Linux, and Windows is not supported yet. The build script uses `clang` unless the `CC` variable names another compiler. Pudu 0.1.6 is needed only for Pudu programs, and Node.js 20 or later is needed only for the JavaScript package.

## Get the code and build the engine

Clone the repository and enter its folder.

```bash
git clone https://github.com/chrismichaelps/pudu-lang-pudn.git
cd pudu-lang-pudn
```

The build script produces the shared library `libpudn_sdk` and the `pudn` command in the package folder.

```bash
bash packages/sdk/native/pudn_sdk/build.sh
```

Add that folder to `PATH` for the current shell, from the repository root, and check that the command runs.

```bash
export PATH="$PWD/packages/sdk/native/pudn_sdk:$PATH"
pudn --version
```

## Share a file

The `share` command starts a background session when none is running. The session hashes the file, then prints a `pudn://` link. The link stays valid only while that session is open.

```bash
pudn share ./movie.mp4
```

## Download the file

On another computer with the engine built the same way, pass the whole link in quotes. The `get` command downloads the object into the given folder, and the session then keeps seeding it.

```bash
pudn get "pudn://v1/..." --to ~/Videos
```

The next pages explain the link in [Links](links.md), the sharing options in [Share a file](share.md), and playback while the download runs in [Watch while it downloads](watch.md). Every option of every command is listed in [Command line](command-line.md).
