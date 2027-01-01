# PUDN Simulation and Security Laboratory

The laboratory is a standalone C11 package. It builds one command, `pssl`, which runs simulated and real experiments on the peer protocol of PUDN, attacks live programs on the same computer, and searches for inputs that break a parser. It needs no virtual machine and links with nothing of PUDN. It is a test instrument: it is not a runtime, and it is not a production component of any program in this repository.

## Scope

The laboratory reads the programs under test only through their command lines, described by adapter files in `adapters/`, and through the sockets and folders of this computer. Its own wire, cryptography, and model code are separate from the programs under test, so a fault in a program is not hidden by the same fault in the laboratory. Each run is judged against scenarios and acceptance criteria, and each result says what kind of evidence stands behind it (see the section on evidence).

## Build and first run

The package needs a C11 compiler and nothing else. From the root of the repository, run `bash packages/lab/build.sh`. The result is `packages/lab/dist/pssl`. The script accepts `release` (the default), `debug`, and `analyze`, and it honours the variable `SANITIZE` with `address`, `undefined`, or `thread`.

The first run takes three commands. `pssl init` makes a workspace, which is a folder named `pssl-workspace` unless `PSSL_WORKSPACE` or `--workspace` names another. `pssl run one-to-one` runs the scenario of one producer and one consumer in the logical mode, which needs no program. `pssl list scenarios` shows every scenario with its mode, tier, and title.

## Commands and exit codes

The command takes one of the words below, then its words and options. Options may appear anywhere after the command.

| Command | Words | Purpose |
| --- | --- | --- |
| `init` | `[FOLDER]` | make a workspace |
| `scenario` | `check`, `show`, or `new NAME...` | check scenarios, show one with its parts joined, or print one to begin from |
| `run` | `[SCENARIO\|FOLDER]...` | run experiments; without a name, all that the filters let through |
| `replay` | `RUN\|BUNDLE` | run it again and compare |
| `list` | `[scenarios\|runs\|attacks\|targets\|adapters\|kinds\|instruments]` | what there is |
| `inspect` | `SCENARIO\|RUN\|BUNDLE` | what it is made of |
| `report` | `RUN\|FILE` | a report in another format |
| `benchmark` | `SCENARIO` | repeat it, and compare implementations with `--with` |
| `stress` | `SCENARIO` | raise the load, along one dimension with `--vary` |
| `conformance` | `[IMPLEMENTATION]...` | every implementation against every other |
| `fuzz` | `PROGRAM [TARGET]` | search for inputs that break engine, own, or planted |
| `security` | `IMPLEMENTATION` | known attacks against programs on this computer |
| `network` | `profiles`, `walls`, or `check` | named conditions, what isolates programs here, and whether the model fits |
| `node` | `serve FILE` | a participant of the laboratory for another program to meet |
| `relay` | none | a relay of the laboratory for another program to use |
| `cleanup` | none | end what is left of runs; `--all` removes them too |

The exit codes follow the verdict of a result. A passed result ends with 0, a failed one with 1, an environment error with 3, an inconclusive one with 4, and a result in which nothing was executed with 5. A check that the system does not support ends with 77. A usage error, such as an unknown command or option, ends with 2. The laboratory prints the verdict of each check as `passed`, `failed`, `inconclusive`, `not executed`, `unsupported`, or `environment error`.

Among the options are `--workspace`, `--adapters`, `--scenarios`, `--fuzzers`, `--mode`, `--seed`, `--timeout`, `--memory`, `--events`, `--set PLACE=VALUE`, `--program NAME=PATH`, `--format text|json|csv|markdown`, `--output FILE`, `--category`, `--tier 1..4`, `--match`, `--repeat`, `--with`, `--vary`, `--values`, `--corpus`, `--runs`, `--time`, `--only`, `--port`, `--size`, `--behaviour`, `--bundle`, `--grow`, `--all`, `--allow-network`, `--verbose`, and `--quiet`. `pssl help` prints them with their meaning.

## Execution modes and fidelity

A scenario names one of four modes, and `--mode` overrides it. The field `fidelity` of every report records the mode that ran.

The logical mode runs models only. Nodes are simulated, the network is a model of delay, loss, and bandwidth, and time advances in the laboratory's own steps. It runs no program and needs no isolation, so it is the fastest mode and the one that all of tier 1 uses.

The process mode runs real programs on this computer, each as a separate process, behind the walls described below. Proxies between them impose the delay, loss, and bandwidth of a scenario. The mixed mode runs models and real programs in one experiment, so that a large population of models can meet a few real programs. Both modes report the same evidence kind for their checks.

The network mode is the only mode in which an experiment may leave this computer. It refuses to run unless `--allow-network` is given, and it then reports the refusal as not executed, with evidence of the network kind.

## Simulated and real evidence

Acceptance criterion 20 of the specification says that simulated and real evidence must be told apart, and every result of the laboratory carries that distinction.

The report labels each check and each metric with one of five evidence kinds, and the labels are the exact words that appear in the JSON and text reports. `simulated` marks a result that came from the logical model. `real process` marks a result measured on programs that ran on this computer. `real network` marks a result measured on a network that leaves this computer, which only the network mode can produce. `inferred` is defined for a result drawn from other results, and no check in the present code is assigned it. `unverified` marks a result that the laboratory could not measure, such as a scenario that failed validation or a step that did not run.

A logical run shows how the protocol behaves when its rules are followed in the model. It cannot show what a program does with bytes that the model did not generate, how a real scheduler delays a process, or how a real operating system limits memory. A real process on this computer shows those things for the programs it ran, on this system, with this load. It does not show the behaviour of a real network with its routing, its queues across many hops, or its other users.

Loopback with proxies is still not a real network. The proxies impose the figures of a scenario on traffic that never leaves the machine, so they measure how a program reacts to those figures. They do not measure the figures themselves. For that reason a result from the process mode says so in its evidence kind, and a result from the network mode is the only one that can claim a real network.

`pssl network check [IMPLEMENTATION]` compares the two. It runs the same transfer in the logical model and between real programs, in several sizes. It reports the time in each, and it passes a row only when the ratio of the real time to the model time lies between 0.5 and 2.0. The check states that the model leaves out the start of programs and their own waiting, so only the order of magnitude must agree. A check that fails means that the model does not describe the program well enough for the figures to be compared.

## Scenarios

A scenario is a JSON file in `scenarios/`, grouped by folder. Its fields are `schema` (1), `id`, `title`, `category`, `mode`, `seed`, `timeoutMs`, `object` (with `size` and `blockSize`), `participants` (each with a `group`, its `roles`, and a `count`), `invariants` (rules that must hold throughout), and `expect` (metrics with a `min`, a `max`, or both). The file `scenarios/functional/one-to-one.json` is the smallest example. It names one producer and one consumer, a 2 MiB object in 64 KiB blocks, the invariants `verified-only`, `identity`, `authorized`, and `valid-transitions`, and one expectation, that at least one transfer completes.

The category is one of the folders of `scenarios/`. The tier of a scenario is derived by the laboratory and not written in the file. Logical scenarios are tier 1. Real scenarios are tier 2, or tier 3 when their category is security or fuzzing. Scenarios of the categories long-running, stress, and performance, and those with more than 5000 nodes, are tier 4.

`pssl scenario check` validates every file. `pssl scenario show NAME` prints one with its parts joined, and `pssl scenario new NAME` prints a file to begin from.

Six scenarios were added on 2026-12-30 and all passed. Four run real programs: `real-loss-five-percent`, `real-loss-ten-percent`, `real-distant-and-uneven`, and `real-half-crash`. Two are simulated: `half-the-crowd-crashes` and `one-slow-source`. The comparison of choice orders in `one-slow-source` is simulated evidence. The model now applies the exact rarest-first rule, which counts every block and chooses among equal blocks by chance (`choose_rarest` in `src/sim/world.c`). For seeds 1 to 5 the median completion of a run was 75.8, 64.7, 59.6, 64.3, and 60.6 seconds for random choice, with a mean of 65.0 seconds, and 71.7, 61.3, 56.6, 64.3, and 55.7 seconds for exact rarest first, with a mean of 61.9 seconds. Rarest first was faster in four seeds, equal in one, and about 5 per cent faster on average. Five seeds of one scenario are limited evidence. The earlier rule, which looked at six candidates, had shown no gain.

## Tiers

The tiers are the cost of a run. Tier 1 is logical, fast, and runs on every change, on Linux with two compilers and on macOS. Tier 2 runs real programs and needs the programs built. Tier 3 adds attacks and fuzzing against them. Tier 4 holds the long experiments, the raised loads, and the full conformance suite, and it runs once a week or on request. The filter `--tier N` selects one of them.

The script `test/criteria.sh TIER WORKSPACE` shows what each of the twenty acceptance criteria rests on, by doing the work. A criterion whose tier was not requested is reported as not executed, and never as passed.

## Determinism, seeds, and replay

Each report holds the SHA-256 digest of every program that ran and of the laboratory itself, and a replay names a program whose build differs from the one recorded. A report lists the settings that had no effect in the mode that ran, and it notes participants that did not finish when the scenario does not demand that they finish.

All chance in a logical run comes from one whole number, the seed, which is given by `--seed` or by the scenario. Two runs with the same seed, scenario, and version of the laboratory produce the same events. The report records the seed and a fingerprint of the scenario, so that a result can be identified.

A run writes a folder in the workspace. `pssl replay RUN` runs the same experiment again and compares the new events with the old ones. A bundle is a folder that carries a run to another computer: it holds what the experiment ran on, and `pssl replay BUNDLE` runs it again there. `--bundle` writes a bundle even when every check passed, and a failed run writes one in any case. A result with a difference on replay is reported as failed.

## Adapters

An adapter is a JSON file in `adapters/` that tells the laboratory how to start an implementation. The file `pudn.json` describes the session engine through its command line, and `pudn-node.json` and `reference-peer.json` describe the other two implementations shipped with the package. Each adapter names the program, its environment variables, and one entry for each command the laboratory may ask of it.

The commands are `daemon`, `share`, `fetch`, `relay`, `directory`, `box`, `circle`, and `stop`. Each command has `args`, a list of words in which the names in braces are filled in by the laboratory: `{port}`, `{folder}`, `{output}`, `{input}`, `{block}`, `{link}`, `{relay}`, `{directory}`, `{upload}`, and `{download}`. A command may have `options` that add words when a scenario needs them. The field `ready` names a line that the program prints when it can take work, and the laboratory waits for that line before it proceeds. The field `beyond` names, for each attack, why the implementation cannot be attacked in that way, which is then reported as unsupported.

To add an implementation, write an adapter that names the program and gives its commands. No C code changes. `pssl list adapters` shows the adapters that the workspace sees, and `--adapters` points at another folder.

## Attacks

`pssl security NAME` runs the known attacks against one implementation. The victims are `peer`, `relay`, `directory`, `gateway`, `fetcher`, `box`, `circle`, and `channel`. Each attack is a row of a table in `src/security/`: the attack file `attack.c` for the peer, relay, directory, gateway, and fetcher, and `sending.c` for the box and the circle. The box has nine attacks and so does the circle. Each row names the attack, what it does, the victim it targets, and the function that performs it. To add an attack, write the function and add a row to the table of its victim.

A pass means that the attacks which were tried were refused. It does not mean that the program is secure against any attack that was not tried. The link of an object cannot be revoked. A channel can take back what it names, and the eight attacks on the victim `channel` (in `src/security/channel.c`) test that: forged and damaged notices, a notice from before a newer one, from before a withdrawal or an end, a request for what the owner took back, messages that belong to objects and boxes, and a line of 2,000 questions. The report lists what each attack did and what the program returned, so a reader can see the list that was covered.

## Fuzzing

`pssl fuzz PROGRAM [TARGET]` searches for inputs that break a parser. PROGRAM is `engine` for the programs under test, `own` for the laboratory's own parsers, or `planted` for deliberate defects, which show that the search finds what it should. Without a target, every target of the program runs. A target is a function that accepts any bytes and must neither crash, hang, nor break a promise of its own.

The inputs begin from a corpus, which is a folder in `corpus/` with one subfolder for each kind of input, such as `corpus/invitation`, `corpus/link`, or `corpus/handshake`. Each input that reaches code that nothing reached before is kept and changed in turn. The targets of the engine are listed in `fuzz/engine.c`, and those of the laboratory's own parsers in `fuzz/own.c`.

The targets of the engine are those listed in `fuzz/engine.c`, among them `calls`, `directory`, `edits`, `kept-channels`, `kept-drops`, `kept-objects`, `notice`, `replies`, `requests`, and `talk`. The script `fuzz/build.sh` builds the programs, and `OUTSIDE=fuzzer fuzz/build.sh` builds the engine for the fuzzing engine of the compiler, which calls each target by its usual name, as `fuzz/outside.c` describes.

A finding is an input that broke a target. Findings are saved in the workspace, and the search keeps one of each signature. To replay a finding, pass its file as the third word: `pssl fuzz engine invitation FILE`.

## Isolation walls

Programs under test run behind walls. `pssl network walls` prints each wall with `yes`, `partly`, or `no`, and says how it is enforced.

On macOS, a program runs under the system sandbox tool with a profile that limits the network to this computer and limits writes to the folder of the run. Processor time, open files, and file size are limited by the limits of the process. Memory and processor time are summed over the family of a program, that is the program and its children, and they are watched and enforced by the laboratory ten times a second, every 100 ms, which is a partial wall. A short peak between two looks is not seen. A program that has 128 or more relatives alive at once, itself included, is ended as over its limits, because no more are kept count of. Descriptors that the laboratory opened are not inherited by programs under test. Escape detection finds relatives and copies of a program that work in the folder of the run; a program that changes both its folder and its file and leaves its group at once could still escape notice. Containment is by observation and not by a boundary that a program cannot leave, so a pass of the check `leaves-nothing` means that no escaped program was found, and not that none can exist. A network of its own and conditions set by the system are not available to ordinary users, so the laboratory's proxies set the conditions instead.

On Linux, a program runs in a user and network namespace where the system allows one. On the hosted Linux machine used on 31 December 2026, the host refused the namespace, so a network of its own was not exercised there. It sets no new privileges, and it runs behind a system call filter that refuses, among others, `ptrace`, `mount`, `pivot_root`, `chroot`, `setns`, `unshare`, `keyctl`, and `process_vm_writev`. Where the kernel supports the access rules of Landlock, writes are limited to the folder of the run. Memory and processor time carry the same partial wall as on macOS. The Linux walls were run on a hosted Linux machine on 31 December 2026: programs ran behind all of these walls, and the self test confirmed the write, attribute, and process-limit cases, but the other refused calls were not tried one by one. The leak detector was not installed there.

The full report of an audit of this version, with its method, its findings, and its limits, is in `AUDIT.md`.

## Workspace and cleanup

The workspace holds everything the laboratory makes: runs, bundles, findings, and reports. `pssl cleanup` ends the programs that a run left behind, and `pssl cleanup --all` also removes the runs. A run that leaves a program behind is reported as a failed check named cleanup.

## Testing the laboratory

`test/run.sh` builds the laboratory and runs its own tests. It takes one of four kinds: `plain` (the default), `address`, `undefined`, or `thread`. The three sanitizer kinds build with the matching sanitizer and stop at the first error. `test/self_test.c` holds the tests of the laboratory itself, 1224 checks in the plain build. `test/calibration_test.c` holds 64 conditions that compare the network model with expected values, derived from the definitions of the model, and with real sockets through the proxies; the conditions are run one part at a time, and under the instruments the socket part is left out, because it is held against the clock. `test/criteria.sh` is described in the section on tiers.

## Structure and style

The sources are in layers, and the build script enforces the order. The layers are `base`, `crypto`, `model`, `report`, `sim`, `platform`, `wire`, `real`, `security`, `run`, and `cli`. A layer may include only itself and the layers before it, and the build fails when a layer reaches upward.

The C code keeps blank lines around variable definitions, loops, and conditions, so that each stands apart from its neighbours. The script `test/spacing.py` adds the missing blank lines when it runs on a file, and with `--check` it only reports where they are missing.

## Limits

The Linux walls were run on a hosted Linux machine on 31 December 2026, except the network namespace, which that host refused. A translation on one computer was run. Physical networks, a home router, hours of running with real programs, a network namespace on Linux, and Linux on arm64 remain without evidence. Windows is not supported. The logical scenarios `circle-meet`, `circle-wrong-code`, `circle-loss`, and `circle-full` run a model of a circle, and circles of real programs are still tested by attacks and by real processes. A logical run never proves the behaviour of a real network, and a process run never proves the figures of one. The macOS wall does not limit the reading of files. Laboratory reports name the tree as clean, changed, or unknown. The digest of the program stays the digest of that program. When the adapter names a file the program runs, the report records that file as script. If there is no such file, script is none. A replay notes when the script is another one than in the first run. A criterion holds for the scenarios and programs it names.

## Licence

The package is licensed under Apache-2.0, as the sources state.
