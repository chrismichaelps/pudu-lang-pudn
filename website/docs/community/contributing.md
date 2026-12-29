---
title: "Contributing"
description: "Branches, commit format, required checks, and review expectations for changes to PUDN."
---

# Contributing

This page restates the contribution rules in the repository's `CONTRIBUTING.md`. Where the two differ, the file in the repository governs. Work is integrated on the `dev` branch, and `main` is reserved for releases. Feature work is branched from `dev` as `feature/<issue>-<slug>`, fixes use `fix/<issue>-<slug>`, and changes limited to the wiki use `docs/<issue>-<slug>`.

Each commit message takes the form `type(scope): imperative summary refs #<issue>` and cites the tracking issue. Commits are split by unit or subsystem so that each change can be reviewed and bisected on its own. The example below shows one such message in the form that the rules describe.

```text
feat(transport): enforce mission delivery windows on DTN bundles refs #14
```

A pull request targets `dev` and lists every wiki page it updates. It includes the full output of the local verification gates. Changes that affect wire formats, cryptographic suites, `.pudn` descriptors, or the C11 ABI require a decision record under `wiki/decisions/`. Every `.pudu`, `.c`, and `.h` file carries the Apache-2.0 SPDX header, and native C11 code under `native/pudn_accel/` must compile cleanly under `-std=c11 -O3 -Wall -Wextra -Werror`.

The gates are run locally before a pull request is opened, and the continuous integration runs the same sequence. Each gate is a single command, and the list below appears as a code block because a reader executes it in order.

```bash
bash native/pudn_accel/build.sh
pudu check $(find src test tools -name '*.pudu')
pudu fmt --check src test tools
pudu lint src test tools
pudu run tools/Dag.pudu check
pudu test tools/DagTest.pudu
pudu test test
```

Protocol changes require positive, negative, and adversarial assertions, expressed as fact records and checked through the validation rules of the core package. Native C11 changes also add RFC or boundary vectors to `native/pudn_accel/bench/verify_native.c`. Failing gates must be repaired, and they must not be skipped.
