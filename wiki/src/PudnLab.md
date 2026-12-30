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

On Linux the programs run in a user and network namespace where the system allows one, which gives a network of its own. Conditions of the network are set inside that namespace when the traffic control tool is installed, which is also a partial wall. The process sets no new privileges and installs a system call filter that refuses, among others, ptrace, mount, pivot_root, chroot, setns, unshare, keyctl, and process_vm_writev. Where the kernel supports the access rules of Landlock, writes are limited to the folder of the run and the laboratory reports this wall as yes; otherwise it is reported as no. Memory carries the same partial wall as on macOS.

The Linux walls were checked for syntax on the machine where this page was written. They were not run on a Linux host, so their behaviour on Linux is not confirmed here.

## Limits

The laboratory measures what the adapters and scenarios describe. A criterion holds for the scenarios it names and the programs it runs; it does not prove the absence of defects elsewhere. Simulated results describe the model, and their agreement with real runs is a claim that each run must state.

## Referenced by

- [[src/_MOC]]
- [[grammar/c]]
