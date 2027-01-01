# Audit of the laboratory, 2026-12-30

## Summary

This audit reviews `pssl`, the laboratory for the peer protocol of PUDN, at version 1.1.0 (the previous version was 1.0.0). The review ran on one computer: macOS 27.2 on arm64, with 8 processors and 8 GiB of memory. Nothing in this review ran on Linux. The Linux runs that followed are described in the update at the end of this summary.

The laboratory found, and this review corrected, nineteen defects in its own model, accounting, reporting, and process handling. Each of the corrections has a regression condition in `test/calibration_test.c` or `test/self_test.c`. The five that had none of their own at the review now have tests. The mean latency with lost messages is the condition `latency 80 ms with loss: mean of those that arrived` in `test/calibration_test.c`. Datagrams sharing a line are the conditions `datagrams on one line` and `datagrams each on a line of its own` in the same file. The recount in the accounting check is the self test `bytes add up`, which also checks that a partition counts no bytes as received. The commit found in packed references and a separate checkout is the self test `the commit is found`. The note on participants that did not finish is also in the self test `bytes add up`. The self test runs 1224 checks with no failures under the plain build. The later signature tests, the port restriction test, and the volume test were included. The static analysis reports nothing after the correction of two possible null dereferences in new code.

The laboratory can serve as the primary validation environment for PUDN, for functional, fault, integrity, and authorization behaviour with real programs, on macOS and on one hosted Linux machine. The model may be used to explore scale and faults, but never as evidence about the engine. A translation on one computer was run. The laboratory is not yet evidence for physical networks, for a home router, for a network namespace on Linux, for Linux on arm64, or for hours of real running.

Update of 31 December 2026. The review described above ran on macOS, and the Linux evidence came afterwards. On 31 December 2026 the laboratory workflow passed completely at commit 58d89de, on a hosted Linux machine (Ubuntu 26.04 on x86_64) and on macOS. Tier 1 passed with clang and gcc on Linux and with clang on macOS. Tiers 2 and 3 passed on both systems, and all twenty acceptance criteria held on both, including the tests under the memory instruments, fuzzing, and real programs. Tier 4 was not run. On the Linux host, programs ran behind all of these walls: no new privileges, the system call filter, the limits of the process, and writes limited to the folder of the run through the access rules of Landlock. The self test confirmed that a file outside the folder could not be written, that the attributes of a file could not be changed, and that the limits of a process held. The other calls that the filter refuses were not tried one by one. The host refused the network namespace, so a network of its own was not exercised there, and neither were the conditions of the network set by the system. The leak detector was not installed there. Continuous integration also found three defects after the review, all now corrected: the laboratory stayed in a half made network namespace when the host refused its setup; a proxy waited with a sleep while a partition held both ways, which ended late on a slow computer; and the test of a crashing child depended on a signal handler of the instrument. The calibration now has 62 conditions instead of 56. The return after a partition is timed eleven times and judged by the median. The round trip uses 15 ms each way, and the round trip and the median under loss subtract the lateness with which the computer ends its own waits, measured beside each echo; the allowed margins did not change. A translation on one computer was run. Still without evidence are physical networks, a home router, hours of running with real programs, a network namespace on Linux, and Linux on arm64.

## Method

The expected values of the network model were derived from the definitions of the model, independently of the code that implements them. The file `test/calibration_test.c` held 56 conditions at the time of the review, and it holds 64 conditions after the later changes. They cover delay, rate, loss, bursts, order, the total time of a transfer, partitions, shared lines, and the same conditions on real sockets through the proxies. Before the corrections described in section 4, 15 of the 56 conditions failed; after them, none fails. All conditions on real sockets held from the start.

Most defects that were confirmed were given a regression condition in the calibration test or in the self test. Five had no test of their own at the review, and those tests were written afterwards, as section 12 lists. The scenarios of the laboratory were then run with real programs. The security campaign was run with the attacks of `pssl security pudn`. The scale runs used the model with no real programs. The review did not run any scenario on a Linux host; the Linux runs came later, as the update in the summary records. An hour-long run was made in the model only, through the scenario `an-hour-of-peers`, and none was made with real programs.

## 1 Implementation inventory

The C sources are divided into eleven layers. The following table gives the number of files and the number of lines in each layer.

| Layer | Files | Lines |
| --- | --- | --- |
| base | 3 | 1227 |
| crypto | 3 | 573 |
| model | 1 | 1062 |
| report | 2 | 687 |
| sim | 7 | 2994 |
| platform | 4 | 1944 |
| wire | 6 | 1811 |
| real | 8 | 3479 |
| security | 5 | 2952 |
| run | 5 | 1877 |
| cli | 3 | 1351 |

The laboratory links no code of PUDN. It runs the programs under test through adapters, which are described in the folder `adapters/` as JSON files. The layer `wire` is an independent implementation of the protocol, used as a participant and as an attacker. It is evidence that a second implementation agrees with the description, and it is no proof that the real engine is correct. The laboratory uses no external library apart from those of the system.

## 2 Architecture and dependencies

The layers depend only downwards, and the build enforces the order, so the dependency graph has no cycle. A layer may include only itself and the layers before it in the list of section 1, and the build fails when a layer reaches upward. This structure makes the cause of a failure easy to locate: a fault in a layer can only come from that layer or from a layer below it.

The simulated and real paths share the scenario and the report layers, so that a check means the same thing in both modes. The adapters are the only point at which the laboratory depends on the behaviour of a program that it did not build itself.

## 3 Verification matrix

The following table lists what was checked, how, and with what result. A check marked not run was not carried out in this review.

| Subject | Method | Result |
| --- | --- | --- |
| Network model | 56 conditions in `test/calibration_test.c` at the review (62 later) | 0 failing after the corrections; 15 failing before them |
| Real sockets through the proxy | the same conditions on real sockets | held from the start |
| Laboratory's own code | `test/self_test.c`, 1224 checks | 0 failed, plain build |
| Static analysis | the analysis build of the laboratory | nothing reported after two corrections |
| Scenarios | 52 scenarios, of which 47 earlier and 5 new | all pass |
| Network calibration against programs | `pssl network check` | see section 5 |
| Security attacks | `pssl security pudn`, 64 attacks | none succeeded |
| Scale | model runs at 1000 to 100,000 peers | see section 9 |
| Linux walls | continuous integration | not run in this review; run on 31 December 2026 on a hosted Linux host, without a network namespace, which that host refused |
| Hour-long run | `an-hour-of-peers`, in the model only | run in the model; not run with real programs |

## 4 Simulation correctness

Ten of the defects that were confirmed concern the simulation, and each one was corrected; the regression conditions are in the calibration test, including the mean latency with lost messages and the datagram line. The download rate of a receiver was booked in the order of sending. In one case, 4 MB at 1 MB/s from sources at 1 ms and 1000 ms took 8160.6 ms, where about 4000 ms was expected. Burst loss began outside a burst on every new line. A share of 0.02 with a burst length of 8 gave 0.0026, a share of 0.05 with length 10 gave 0.0053, and a share of 0.3 with length 4 gave 0.107, each instead of the stated share. Burst shares above length/(length+1) cannot be reached, and they now fail validation.

The loss of messages above 4096 packets was scaled by a truncated factor. 8000 packets gave 0.0572 resent, where 0.1111 was expected. Bytes that could not cross a partition were counted as received. The end of one partition ended all partitions, and the end of a short stop restarted participants that a longer stop still held, both in the model and with real programs. Each occurrence of a fault now has its own participants. Copies made on the second half of a relayed path were counted without being delivered. Participants started before a fault that was set for the same moment. The mean latency divided by lost messages as well as delivered ones. Datagrams did not share a line, so the queue, the rate, and the drop rate did not apply to them.

The model now gives each of the names corrupt, substitute, truncate, malformed, replay, false-offer, and sybil its own effect. Local simulated runs passed: `hostile-corrupt` with 5 events `integrity.refused`; `hostile-substitute` with 5 events `integrity.other`, where the model marks the answer as the content of another block and keeps the asked number; `hostile-truncate` with 5 events `integrity.short`, where the answer is half the block; `hostile-malformed` with 5 events `protocol.not_opened`; `hostile-replay` with 5 events `protocol.out_of_order`, where the first block answer is kept and a later answer repeats the earlier count; `hostile-false-offer`, which still claims every block and answers empty; `sybil-crowd`, where `sim_transfer_completed` was 10, sybil no longer answers empty on purpose and no longer claims blocks it does not have, and many names still share one address; and `corrupt-relay`. The plain laboratory run passed 1201 checks with 0 failed and 62 calibration conditions with 0 not as defined. The self test identity case still uses substitute with a peer that does not verify, and that case passed. These are simulated runs, not real programs and not a physical network. The real participants in `real/peer.c` differ from one another, so the model's behaviours cannot be read as equal to the real ones.

## 5 Network calibration

Calibration compares the model with the same scenario run through real programs and real proxies. The command `pssl network check` gives one ratio for each line, where the measured time divided by the modelled time must lie between 0.5 and 2.0. The three lines were run once each.

| Line | Model (ms) | Programs (ms) | Ratio |
| --- | --- | --- | --- |
| narrow | 3042 | 3144 | 1.03 |
| distant | 1993 | 2329 | 1.17 |
| lossy | 2215 | 2335 | 1.05 |

One run per line is not a statistical estimate. The ratios show that the model and the real proxies agree within the stated range for these lines, and nothing more.

The proxies also differ from a real network in ways that are listed in section 11. Loss over real proxies is a pause, as the system's transport would make it, and no packet is dropped. The bandwidth of a proxy is shared by its connections in each direction. Duplicates and damage made by a proxy alter the byte stream. On macOS, when a run places proxies between programs, each program may connect only to the ports it was given. Linux without a network of its own cannot apply that restriction, so peers there can still bypass a proxy.

## 6 Process isolation

Programs under test run behind the walls described in the README. The review tested the following. Killing the laboratory with signal 9 during the scenario `real-crash` left three programs running. The command `pssl cleanup` ended all three, from the ledger of the workspace, and the identity of a program is its number together with its start time, so that a reused number is not mistaken for the program. A failed run was replayed from its bundle with the same events.

Escape detection finds relatives of a program and copies of the same program that are working in the folder of the run. A program that changes both its folder and its file, and leaves its group at once, could still escape notice. The campaign counts such escapes under the check `leaves-nothing`, which fails the scenario when a program is still running or has escaped at the end of the run. In the review, a program that left its group was previously not noticed at the end of the run. It is now ended and the check fails. A program that has 128 or more relatives alive at once, itself included, is ended as over its limits, because no more are kept count of. Containment is by observation and not by a boundary that a program cannot leave, so a pass of the check `leaves-nothing` means that no escaped program was found, and not that none can exist.

Before a program starts, the child closes every descriptor beyond the three standard ones, so that no descriptor opened by the laboratory is inherited by a program under test.

## 7 Security findings

Sixty-four attacks of `pssl security pudn` were run against the programs, and none succeeded, with the command returning exit code 0. The output of a program is capped, and the rest is dropped. Links, tokens, and the home folder are redacted in bundles. The result shows that the tried attacks were refused. It does not show that a program is secure against an attack that was not tried.

The macOS wall does not limit the reading of files. A reader of the home folder by a program under test is therefore not stopped by the sandbox profile, and this is listed among the limits. The digest of the program stays the digest of that program. When the adapter names a file the program runs, the report records that file as script. If there is no such file, script is none. A change in the script alone then changes the report.

## 8 Resource accounting

Memory and processor time are summed over the whole family of a program, meaning the program and its children, and they are watched ten times a second, every 100 ms, in `platform/process.c`. A short peak between two looks is missed. This is a partial limit, which the review records as such.

Before the review, the memory and processor time of child programs were not counted and not limited. The check of accounting compared a number with itself, so it could never fail. It now counts the connections of each participant anew. The settings `relay.pending` and `relay.bandwidthPerHost` were read and never used. They have been removed, and the laboratory now refuses them. Settings that have no effect in a given mode were previously ignored. The check `settings carried out` now reports them as unsupported and lists them.

## 9 Performance baseline

The model was run at several sizes with no real programs. The figures show the cost of the simulation itself.

| Peers | Time (s) | Memory (MiB) | Events |
| --- | --- | --- | --- |
| 1,000 | 0.01 | 4 | 60,430 |
| 10,000 | 0.12 | 20 | 684,844 |
| 50,000 | 0.71 | 75 | 3,548,199 |
| 100,000 | 1.64 | 157 | 7,254,892 |

Validation refuses 200,000 peers. The rate is about 4.4 to 6 million events per second, with an object of 64 KiB.

Real programs were run with 2, 8, 16, and 32 consumers. All runs completed.

| Consumers | Whole run (s) | Processor time (s) |
| --- | --- | --- |
| 2 | 1.53 | 0.35 |
| 8 | 3.35 | 1.54 |
| 16 | 5.88 | 3.97 |
| 32 | 10.3 | 8.10 |

These are single measurements on one computer, and they are a baseline for later comparison, not a benchmark of PUDN.

## 10 Readiness for PUDN

The laboratory is ready to validate PUDN functionally with real programs on macOS and on one hosted Linux machine. All 52 scenarios passed in this review, and the Standard catalogue maps each of the fifteen subjects to the scenarios that test it. A translation on one computer was run. The laboratory is not yet evidence for a physical network, for a home router, for a network namespace on Linux, for Linux on arm64, or for a run lasting hours.

## 11 Incomplete or misleading capabilities

The following limits were found. Each is stated here so that a reader does not take the laboratory to show more than it does.

The model now gives each of the names corrupt, substitute, truncate, malformed, replay, false-offer, and sybil its own effect. Local simulated runs passed: `hostile-corrupt` with 5 events `integrity.refused`; `hostile-substitute` with 5 events `integrity.other`, where the model marks the answer as the content of another block and keeps the asked number; `hostile-truncate` with 5 events `integrity.short`, where the answer is half the block; `hostile-malformed` with 5 events `protocol.not_opened`; `hostile-replay` with 5 events `protocol.out_of_order`, where the first block answer is kept and a later answer repeats the earlier count; `hostile-false-offer`, which still claims every block and answers empty; `sybil-crowd`, where `sim_transfer_completed` was 10, sybil no longer answers empty on purpose and no longer claims blocks it does not have, and many names still share one address; and `corrupt-relay`. The plain laboratory run passed 1201 checks with 0 failed and 62 calibration conditions with 0 not as defined. The self test identity case still uses substitute with a peer that does not verify, and that case passed. These are simulated runs, not real programs and not a physical network. The real participants differ, so the model's behaviours cannot be read as equal to the real ones.

Loss over real proxies is a pause and not a dropped packet. The bandwidth of a proxy is shared by its connections in each direction. Duplicates and damage made by a proxy alter the byte stream. On macOS, when a run places proxies between programs, each program may connect only to the ports it was given. A delayed run of one producer and two consumers then stayed on the proxy ports. Linux without a network of its own cannot apply that restriction, so peers there can still bypass a proxy. The report of real programs prints `sim_network_latency` as the time the proxy held the bytes. On a line of 150 ms, `real-latency-150` printed 150.613 ms. The calibration condition `sockets: measured delay of a 15 ms line` measured 16.032 ms. On macOS, a real participant with a capacity smaller than the object, or named by `fill-storage`, writes on a volume of its own. `real-full-disk` passed: one of two consumers finished. Linux cannot make such a volume here.

The macOS walls do not limit the reading of files. Laboratory reports name the tree as clean, changed, or unknown. The digest of the program stays the digest of that program. When the adapter names a file the program runs, the report records that file as script. If there is no such file, script is none. A replay notes when the script is another one than in the first run. This review tested no physical network, no address translation and no Linux host. The Linux runs of 31 December 2026 are recorded in the update in the summary.

## 12 Remediation plan

The defects confirmed in this review were corrected. Each has a regression condition in the calibration test or in the self test. The five that had none of their own at the review now have tests, and those tests are named in task 2 of section 13: the mean latency with lost messages, datagrams sharing a line, the recount in the accounting check, the commit found in packed references and a separate checkout, and the note on participants that did not finish. The limits that remain are those of section 11. Their remedies are the tasks of section 13, in the same order of priority, and the first task, a run on a Linux host, is a precondition for the others to be counted as evidence.

## 13 Proposed phase 2 tasks

The following tasks are proposed in order of priority.

1. Obtain a host that permits a network namespace, so that the Linux walls can be tested with a network of their own, and run tier 4, which has not been run on Linux.
2. Write tests for the five corrections that have none of their own, listed in section 12. Done. The mean latency with lost messages is the condition `latency 80 ms with loss: mean of those that arrived` in `test/calibration_test.c`. Datagrams sharing a line are the conditions `datagrams on one line` and `datagrams each on a line of its own` in the same file. The recount in the accounting check is the self test `bytes add up`, which also checks that a partition counts no bytes as received. The commit found in packed references and a separate checkout is the self test `the commit is found`. The note on participants that did not finish is also in the self test `bytes add up`.
3. Contain programs on Linux with a boundary of the system, such as a namespace for process numbers or a control group, so that containment does not depend on observation.
4. Run an hour of real programs.
5. Shorten the recovery after a relay returns. Done. The scenario `real-relay-returns` measured the recovery: with the only relay away for 1.5 s, the transfer ended about 19 s after the return of the relay in one observation, where 8 MiB at 2 MB/s need a little over 4 s.
    A downloader also offers the blocks it holds, so it waits at the relay too, and the relay calls those who wait in turn. The relay could therefore join a downloader with itself. In the C engine such a connection was left only after 10 s without a useful block, and in the JavaScript package it was never left. The downloader also doubled its wait after each failure, up to 64 s in C and 60 s in JavaScript, even for a relay that had just delivered, and a sharer joined again only after a fixed 5 s. The earlier cause named in this review, the doubling of the wait and the 5 s registration, was only part of the cause.
    Both ends of a connection already hold the same session key, and with the correction a session recognises a connection to itself by a digest of that key and asks the relay again (`src/mirror.c` in the C engine and `src/peer/exchange/mirror.js` in the JavaScript package). A relay that gave a block within the last ten minutes is asked again after at most 2 s. A sharer joins again after 0.5 s, doubling to 5 s, each wait shortened by chance by up to half. The JavaScript package also leaves a relayed peer that has had nothing new for 10 s. The wire protocol is unchanged.
    The measurement with `real-relay-returns` on macOS, three runs for each length of outage, runs from the return of the relay to the end of the transfer, and includes about 3 s for the remaining data. An outage of 1.5 s gave 5.8 to 7.6 s, an outage of 3 s gave 4.1 to 6.4 s, and an outage of 6 s gave 3.2 to 9.6 s. The earlier code gave 11.0 to 22.4 s for the outage of 6 s, and 7.7 s in three runs for the outage of 1.5 s. Visits to channels and to people's devices keep their own waits, which are up to 60 s, and 8 s while a code is shown.
6. Run several relays with real programs. Done. `pssl scenario check` accepted `real-relays` and `real-relay-failover`, and both passed on one computer: `real-relays` in 1.88 s in process mode with real process evidence. `real-relay-failover` passed in 4.89 s after 4 programs started, a fault stopped one relay at about 1.88 s, the transfer completed at about 3.52 s with 8388608 bytes, and the other relay stayed until the end.
7. Share bandwidth between the connections of a proxy. Done. The condition `sockets: two connections share 2 MB/s` measured two connections that each carry 2 MB finishing together in 2.0556 s.
8. Add address translation. Done. A hidden real program listens on an inside port. A translator listens on the outside port and closes every connection that arrives there. The laboratory connects to the inside port for its own checks. The process scenario `real-translated` passed in 1.57 s. The transfer completed. `sim_translation_refused` was 2. The check `translated` passed: each outside port closed without an answer while the inside port answered. `real-relay` passed in 1.47 s and `real-relay-returns` passed in 12.63 s with the same translation on the hidden producer. The plain laboratory run passed 1201 checks with 0 failed and 62 calibration conditions with 0 not as defined. The outside connection is accepted and then closed. The check reads that close. A connect alone succeeds. This is address translation on one computer. It is not a home router and not a physical network.
9. Distinguish the model behaviours, or remove the names that mislead. Done. The model now gives each name its own effect. Local simulated runs of `hostile-corrupt`, `hostile-substitute`, `hostile-truncate`, `hostile-malformed`, `hostile-replay`, `hostile-false-offer`, `sybil-crowd`, and `corrupt-relay` passed. The plain laboratory run passed 1201 checks with 0 failed and 62 calibration conditions with 0 not as defined. These are simulated runs, not real programs and not a physical network.

## Standard catalogue

The catalogue PSSL-001 to PSSL-015 maps each subject to the scenarios that test it. The evidence column follows the mode of each scenario: a scenario in process mode gives real process evidence, a scenario in logical mode gives simulated evidence, and a mixed scenario gives both.

| Number | Subject | Scenario | Evidence |
| --- | --- | --- | --- |
| PSSL-001 | two nodes | real-one-to-two | real process |
| PSSL-002 | four or more peers, one to many | real-eight-consumers | real process |
| PSSL-003 | peer disconnect | real-crash; crash-and-restart | real process; simulated |
| PSSL-004 | relay failure | real-relay-returns; relay-failover | real process; simulated |
| PSSL-005 | 150 ms latency | real-latency-150 | real process, behind proxies |
| PSSL-006 | 1% loss | real-loss-one-percent | real process, behind proxies |
| PSSL-007 | slow peer | real-slow-peer | simulated and real process |
| PSSL-008 | corrupted block | real-corrupt-server; hostile-corrupt | simulated and real process; simulated |
| PSSL-009 | malformed descriptor | fuzz corpus `descriptor`; real-malformed-messages | fuzzing; simulated and real process |
| PSSL-010 | storage interruption | real-damaged-copy; full-disk; lost-writes | real process; simulated |
| PSSL-011 | partition | real-partition | real process |
| PSSL-012 | reconnection | partition-and-return; real-partition | simulated; real process |
| PSSL-013 | unauthorized request | without-the-link; the authorized check of every real run | simulated; real process |
| PSSL-014 | concurrent transfers | real-eight-consumers | real process |
| PSSL-015 | long run | an-hour-of-peers | simulated |

The timeouts and assertions of each scenario are those written in its file in `scenarios/`.

## Answers to the questions of the review

On architecture, the layers depend only downwards and the build enforces it, so there is no cycle, and a failure can be traced to a layer and to the layers beneath it. The laboratory links no PUDN code and tests the engine only through the programs and adapters.

On simulation, the model's definitions were turned into expected values independently of the code, and 56 conditions at the review, and 62 after the later changes, check them. Nineteen defects were found and corrected, and each now has a regression condition. The model now gives each behaviour name its own effect, and section 11 records the local simulated evidence.

On the network, the model agrees with real proxies within 0.5 to 2.0 for three lines, measured once each. The proxies differ from a real network in the ways listed in section 11, so the model and the proxies are calibrated only for the conditions tested.

On processes, a kill of the laboratory leaves programs running, but the ledger lets the cleanup end them. The escape detection finds relatives and copies, but not a program that changes both its folder and its file and leaves its group at once.

On reporting, the reports hold the digests of the programs and of the laboratory, and they name a program that is another build when a replay is attempted. Laboratory reports name the tree as clean, changed, or unknown. When the adapter names a file the program runs, the report records that file as script. If there is no such file, script is none. A replay notes when the script is another one than in the first run. A report notes the participants that did not finish when the scenario does not demand it, and it lists the settings that had no effect in the mode that ran.

On integration, the laboratory uses adapters, described as JSON files, and it runs the programs through their command lines. A new program needs an adapter and no change in the laboratory.

On extensibility, a scenario is a JSON file in `scenarios/`, a check is a row in the model, and an attack is a row in a table in `src/security/`. Each of these is added without changing the layers beneath.

On scale, the model handled 100,000 peers in 1.64 s with 157 MiB, and it refuses 200,000 peers. Real programs were run only with up to 32 consumers.

On reproducibility, the same seed, scenario, and build give the same trace, and a failed run is replayed from its bundle with the same events. The digests of the trace and the programs are recorded.

On scientific validity, the laboratory produces evidence for the functional, fault, integrity, and authorization behaviour of the programs on this computer. A translation on one computer was run. It does not produce evidence of hours of running with real programs, of Linux on arm64, of physical networks, of a home router, or of a network namespace on Linux.

On operational safety, the programs run behind walls that are partial on macOS and on Linux, where the walls were run on a hosted machine on 31 December 2026 without a network namespace. The attacks tried all failed. The macOS wall does not limit the reading of files, and this is a known limit.
