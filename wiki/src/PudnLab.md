---
type: module
package: packages/lab
tags: [module, laboratory, c11, simulation, security]
aliases: [Laboratory, pssl]
---

# PudnLab

The laboratory is a C11 package in `packages/lab`. It builds one command, `pssl`, into `packages/lab/dist/`. The package does not depend on PUDN internals: it carries its own wire, crypto, and model code, and it reaches the PUDN programs only through adapter files in `adapters/` (`pudn.json`, `pudn-node.json`, `reference-peer.json`) that name a command line for each program. A protocol change is judged by the same scenarios as before.

## Layers

`build.sh` compiles the sources in a fixed order of layers: `base`, `crypto`, `model`, `report`, `sim`, `platform`, `wire`, `real`, `security`, `run`, `cli`. A layer may include only itself and the layers before it. The build fails when a layer reaches upward, because that is the first step toward a cycle. The build uses `-std=c11 -Wall -Wextra -Werror -Wshadow -pthread`, with `-O2` for a release, and a sanitizer when the environment names one.

## Simulated and real evidence

Two kinds of experiment run side by side. Those in `src/sim/` use a logical model of peers, links, faults, and storage; they are deterministic from a seed and cover many roles at once. Those in `src/real/` start real programs as separate processes, place them behind proxies that impose loss, delay, and bandwidth, and judge what they send and receive. The report of each run states which kind produced each result, and a criterion never passes on simulated evidence alone where it claims a real program. The `mixed` fidelity marks a run in which models and real programs share one experiment.

## Scenarios and corpus

Scenarios are JSON files grouped by category in `scenarios/`: functional, fuzzing, interoperability, long-running, network, performance, protocol, recovery, regression, security, storage, and stress. Inputs for the parsers live in `corpus/` (descriptor, film, handshake, http, json, link, media, reply, scenario, subtitle, unpack, websocket). `fuzz/` holds the programs that search for inputs that break a parser, guided by coverage, for the engine, for the own code, and for planted defects.

## Acceptance criteria

`test/criteria.sh TIER WORKSPACE` shows what each of the twenty acceptance criteria rests on, by doing the work. A criterion whose tier was not requested is reported as not executed, never as passed. Tier 1 covers the criteria that need neither real programs nor attacks: no virtual machine, core in C, logical simulation, deterministic scheduling, network impairment, several roles, relays, hostile participants, storage faults, stress, reports, reproduction, the tests of the laboratory itself, and the separation of simulated from real evidence. Tier 2 adds independent real processes, models and programs in one experiment, limits on resources, and interoperability. Tier 3 adds memory-safety instruments and fuzzing. Tier 4 holds the long experiments and the full conformance suite.

## Continuous integration

The workflow `.github/workflows/laboratory.yml` runs on pushes and pull requests to `main` and `dev`, weekly, and on request. The job `fast` runs tier 1 on Linux with clang, Linux with gcc, and macOS with clang; it builds the laboratory, runs its own tests, checks every scenario, and runs tier 1. Linux with clang also runs a static analysis. The job `criteria` runs after `fast` on Linux and macOS and builds the programs under test first. It runs the tests under the thread sanitizer on Linux, and runs the tier 3 criteria. Tier 4 runs once a week or on request; it runs the long experiments, fuzzes each parser for five minutes, and raises the load to compare implementations. Failed tier 1 runs keep their workspace for thirty days, and the tier 2 and 3 job keeps its workspace for ninety days. Tier 4 keeps its workspace for ninety days as well, according to the workflow.

`test/run.sh` accepts `plain`, `address`, `undefined`, or `thread`, and builds with the matching sanitizer and `-fno-sanitize-recover=all`.

## Walls around programs

A program under test runs behind walls, and the laboratory reports each wall as yes, partly, or no. The walls are not the same on the two systems.

On macOS the programs run under the system sandbox tool with a profile. The profile limits the network to this computer and limits writes to the folder of the run. Processor time, open files, and file size are limited by process limits. Memory is measured ten times a second and enforced by the laboratory, which is a partial wall. A network of its own and a network with conditions set by the system are not available to ordinary users, so the laboratory's proxies set the conditions instead.

On Linux the programs run in a user and network namespace where the system allows one, which gives a network of its own. The hosted Linux machine used on 31 December 2026 refused the namespace, so that network was not exercised there. Conditions of the network are set inside that namespace when the traffic control tool is installed, which is also a partial wall. The process sets no new privileges and installs a system call filter that refuses, among others, ptrace, mount, pivot_root, chroot, setns, unshare, keyctl, and process_vm_writev. Where the kernel supports the access rules of Landlock, writes are limited to the folder of the run and the laboratory reports this wall as yes; otherwise it is reported as no. Memory carries the same partial wall as on macOS.

The Linux walls were run on a hosted Linux machine on 31 December 2026, except the network namespace, which that host refused. The leak detector was not installed there.

## Channel attacks and fuzzing targets

The security victim `channel` has eight attacks in `src/security/channel.c`. They cover forged and damaged notices, replayed notices from before a newer one, a withdrawal, or an end, a request for an object the owner took back, and messages that belong to objects and boxes. The link of an object cannot be revoked, whereas a channel can take back what it names. The engine's fuzzing targets include `kept-channels` and `notice`. None of these attacks is claimed to have run on Linux.

## Validation of 2026-12-30

The laboratory is at version 1.1.0. Its validation is recorded in `packages/lab/AUDIT.md`, which states the method, the nineteen defects that were corrected, most of them with regression conditions and five checked only by running or reading the code, and the limits that remain. The network model was compared with real sockets through the proxies under 56 conditions at the review, and under 57 conditions after the later changes, of which none fails after the corrections, and the three calibrated lines agree with real programs within the range 0.5 to 2.0. Process families are now accounted for and their descriptors are not inherited, and the attacks of `pssl security pudn` all failed. The review itself ran on macOS only. The Linux evidence came afterwards from continuous integration on 31 December 2026, and tier 4 and the hour-long run with real programs have not been carried out.

## Swarm scenarios of 2026-12-30

Six scenarios were added on 2026-12-30 and all passed. Four run real programs: `real-loss-five-percent`, `real-loss-ten-percent`, `real-distant-and-uneven` (300 ms delay, 60 ms jitter, 0.5 % loss), and `real-half-crash` (4 of 8 programs killed and restarted). Two are simulated: `half-the-crowd-crashes` (500 of 1000 peers, all finished, recovery 457 ms) and `one-slow-source` (40 peers, 16 MiB, five seeds). In the simulated `one-slow-source` the model applies the exact rarest-first rule, which counts every block and chooses among equal blocks by chance. For seeds 1 to 5 the median completion was 75.8, 64.7, 59.6, 64.3, and 60.6 s for random choice (mean 65.0 s), and 71.7, 61.3, 56.6, 64.3, and 55.7 s for exact rarest first (mean 61.9 s), with 164.9 to 294.4 s for sequential choice, measured before and unchanged in its rule. Rarest first was faster in four seeds, equal in one, and about 5 per cent faster on average. Five seeds of one scenario are limited evidence, and the earlier rule of six candidates had shown no gain.

## Limits

The laboratory measures what the adapters and scenarios describe. A criterion holds for the scenarios it names and the programs it runs; it does not prove the absence of defects elsewhere. Simulated results describe the model, and their agreement with real runs is a claim that each run must state.

## Sending

The laboratory tests sending as well as the peer protocol. The file `src/security/sending.c` holds nine attacks against a box and nine against a circle, which are the two victims of the sending security table. Each attack has a name, a short description, its victim, and the function that performs it. Against a box the attacks send a call with another code, callers who want something else, a number other than the one promised, offers that break a rule, good offers with bytes changed, a link for something other than was agreed, a link that sends the taker to its own network, a message without an end, and sixty guests who greet and say nothing. Against a circle they send a call with another code, a member that claims to be another one, a member that claims to be the keeper, a member that becomes another device, devices without a usable address, good devices with bytes changed, more devices than a circle holds, a device that changes 3,000 times, and a message without an end. The circle is described in [[subsystems/Circles]].

The file `src/wire/sending.c` is a second implementation of the codes, places, and check digits of sending, written apart from the engine. The file `src/wire/vectors.c` checks it against the sending group of the published vectors in `packages/conformance/vectors.json`. That check makes 18 judgments: seven codes, six refused codes, two devices, and the commitment, the seal, and the six check digits of one conversation. Running `pssl conformance --only serialization` reports 74 published examples of all groups as fitting, none as not fitting, and two left for other implementations to judge.

The fuzz targets named `invitation` exist in the engine and in the laboratory's own parsers. The engine target is in `fuzz/engine.c` and the own target in `fuzz/own.c`, and the corpus of both is `corpus/invitation`. The adapters `box` and `circle` in `adapters/pudn.json` start the engine's box and circle commands, which are the programs the sending attacks speak to.

The conformance suite holds four tests of sending, named in `src/run/conformance.c`: `invitation` (nobody gives without the code), `commitment` (a number that was not promised ends the conversation), `agreement` (only what was agreed to is taken), and `membership` (no device takes the place of another).

## Referenced by

- [[src/_MOC]]
- [[grammar/c]]
- [[subsystems/Circles]]
