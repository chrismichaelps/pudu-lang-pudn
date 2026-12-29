---
type: grammar
language: Pudu
version: "0.1.6"
tags: [grammar]
aliases: [Pudu Grammar, Pudu Laws]
---

# Grammar: Pudu 0.1.6

Sovereign syntax and architectural laws for `@chrismichaelps/pudu-lang-pudn/core`. Every Pudu module is anchored to this page before a single line of code is written.

## Modules and imports

- Every file starts with its FMCF header comment, then `@since("0.1.0")`, then `module Pudn.<Unit>.<Tier>.<Name>`.
- Named imports: `import Pudn.Core.Errors.Error {PudnError, Fallible}`.
- Aliased imports: `import Pudn.Core.Errors.Error as Error`.
- External validator imports use `PuduLangValidator`: `import PuduLangValidator.Rule as Rule`, `import PuduLangValidator.Validator as Validator`, `import PuduLangValidator.Result as Validation`.
- Standard library imports use `Std.*` (`Std.Bytes`, `Std.Crypto`, `Std.Fs`, `Std.Io`, `Std.Json`, `Std.Math.Float`, `Std.Option`, `Std.Order`, `Std.Result`, `Std.Show`, `Std.Sys.Native`, `Std.Test`, `Std.Text`, `Std.Time`, `Std.Types.Record`).
- Reserved keywords never used as identifiers: `where`, `module`.

## Control flow

- Inside a `match` arm, `return` or `break` is wrapped in braces: `case Err(e) => { return Err(e) }`.
- **No nested `match`**: never nest a `match` inside another `match` arm. Extract helper functions, use `?`, `let Ok(v) = ... else { ... }`, `let Some(v) = ... else { ... }`, or `Std.Option.unwrapOr`.
- Fallible calls propagate with `?` inside `Fallible[T]` functions.
- `Result` values are checked with `Std.Result.isOk` and `Std.Result.isErr`.

## Collections, records, and lambdas

- Constant lookup and factory tables use module-level `const TABLE: Map[Kind, Info] = mapOf([...])`.
- Mutable record updates use spread syntax: `Record{..*rec, field: nextValue}`.
- Lambda parameters are always explicitly named (never `_`).

## Attributes and comments (FMCF Comments Law + JSDoc)

- Every `.pudu` file begins with `// SPDX-License-Identifier: Apache-2.0` and `// Copyright (C) 2026 Chris M. Perez Santiago`.
- File header: `/** @Pudn.<Unit>.<Tier>.<Entity> — 5-8 word systemic intent */`.
- Every exported type, function, trait, template, and constant carries `@since("0.1.0")`.
- Public APIs carry JSDoc comments (`/** ... */` with `@param`, `@returns`, `@field`); internal helpers carry concise `///` comments.

## Architectural laws

- **Callback Law**: never write inline `fn(...) -> ...` types in signatures, fields, or tables. Import named aliases from [[src/Pudn/Core/Functions/Callback|Callback]].
- **Kind Factory Law**: every closed `Kind` sum type dispatches through a `const` factory table keyed by the enum. Never re-derive kind facts in an if-ladder or match chain.
- **Zero Magic Values Law**: all protocol bounds, diagnostic codes, magic bytes, and comparison thresholds live as documented `export const` items in a `Constants` tier.
- **Validation Law**: validated types implement `HasValidator` from [[src/Pudn/Core/Validation/Provider|Provider]] and compose schemas with `Rules.schema` and `Rules.check`. Tests verify fact records through `Rules.schema`.
- **Error Alias Law**: never spell out `Result[T, PudnError]` in signatures; use `Fallible[T]`, `Threaded[S, T]`, `Attempt`, `AttemptOn`, `AttemptWith`.
- **Layer & Tier Law**: all imports obey `@root/units.toml` as enforced by `pudu run tools/Dag.pudu check`.

## Gates

| Gate | Command |
| --- | --- |
| Check | `pudu check $(find src test tools -name '*.pudu')` |
| Format | `pudu fmt --check src test tools` |
| Lint | `pudu lint src test tools` |
| DAG | `pudu run tools/Dag.pudu check` |
| DAG suite | `pudu test tools/DagTest.pudu` |
| Tests | `pudu test test` |

## Prohibited patterns

- Nested `match` expressions.
- Inline `fn(...)` types outside `Pudn.Core.Functions.Callback`.
- Magic numbers or magic strings in logic or comparisons.
- Hand-written diagnostic strings where a `Constants.Codes` constant exists.
- References to external frameworks or third-party systems in code or comments.

## Referenced by

- [[00-INDEX]]
- [[architecture/LAYERS]]
- [[grammar/c]]
