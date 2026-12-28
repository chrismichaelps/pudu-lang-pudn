# Contributing to @pudu-lang-pudn/core

The wiki vault under `wiki/` is the architectural source of truth for PUDN. Read [`wiki/00-INDEX.md`](wiki/00-INDEX.md), [`wiki/grammar/pudu.md`](wiki/grammar/pudu.md), and [`wiki/grammar/c.md`](wiki/grammar/c.md) before changing code, and create or update the mirrored module page under `wiki/src/` before editing its source file.

## Branches

- `dev` is the active integration branch where all work lands.
- `main` is release-only and never receives direct feature commits.
- Branch feature work from `dev` as `feature/<issue>-<slug>`, bug fixes as `fix/<issue>-<slug>`, and documentation or wiki updates as `docs/<issue>-<slug>`.

## Commits

Use conventional imperative commits referencing the tracking issue, for example:

```text
feat(transport): enforce mission delivery windows on DTN bundles refs #14
```

Split commits cleanly by unit or subsystem so changes remain reviewable and bisectable.

## Pull requests

- Target `dev`.
- List all updated `wiki/src/` pages and include the full output of the local verification gates.
- Changes affecting wire formats, cryptographic suites, `.pudn` descriptors, or the C11 ABI (`PUDN_ACCEL_ABI_VERSION`) require an ADR under `wiki/decisions/`.

## Code standards

- Every `.pudu`, `.c`, and `.h` file must carry the canonical SPDX header (`SPDX-License-Identifier: Apache-2.0`) and copyright line at the top of the file.
- Imports must obey the 10-layer dependency graph and tier ordering declared in `units.toml`.
- Dispatch every closed `Kind` sum type through a `const` factory table; avoid nested `match` expressions and magic literals.
- Reuse function signatures from `Pudn.Core.Functions.Callback` and error aliases (`Fallible`, `Threaded`) from `Pudn.Core.Errors.Error`.
- Native C11 code under `native/pudn_accel/` must compile cleanly under `-std=c11 -O3 -Wall -Wextra -Werror` using Linux-style multi-line block comments (`/* ... */`).

## Verification gates

Run every gate locally before opening a pull request:

```bash
bash native/pudn_accel/build.sh
pudu check $(find src test tools -name '*.pudu')
pudu fmt --check src test tools
pudu lint src test tools
pudu run tools/Dag.pudu check
pudu test tools/DagTest.pudu
pudu test test
```

## Tests

Every protocol change requires positive, negative, and adversarial regression assertions expressed as fact records checked through `Pudn.Core.Validation.Rules`. Native C11 changes must also add RFC or boundary vectors to `native/pudn_accel/bench/verify_native.c`.
