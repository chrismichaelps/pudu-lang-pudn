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

The laboratory is at version 1.1.0. Its validation is recorded in `packages/lab/AUDIT.md`, which states the method, the nineteen defects that were corrected, each with a regression condition, and the limits that remain. The calibration held 56 conditions at the review and holds 64 conditions after the later changes, of which none fails; the plain self test runs 1224 checks with 0 failed; after the volume change, the address sanitizer build also ran 1224 checks with 0 failed; after the volume change, the undefined sanitizer build also ran 1224 checks with 0 failed. The later tests are latency with loss, datagrams on one shared line and on lines of their own, the accounting of received bytes and of a partition that did not finish, and the commit found in packed references and a separate checkout. A child that left the program's process group counts as escaped only when it wrote that it had left; a child ended while still in the group is not counted as escaped. The three calibrated lines agree with real programs within the range 0.5 to 2.0. Process families are now accounted for and their descriptors are not inherited, and the attacks of `pssl security pudn` all failed. The review itself ran on macOS only. The Linux evidence came afterwards from continuous integration on 31 December 2026. Tier 4 of continuous integration has not been carried out. The hour-long run `real-hour` passed. This is one computer, not a physical network.

## Swarm scenarios of 2026-12-30

Six scenarios were added on 2026-12-30 and all passed. Four run real programs: `real-loss-five-percent`, `real-loss-ten-percent`, `real-distant-and-uneven` (300 ms delay, 60 ms jitter, 0.5 % loss), and `real-half-crash` (4 of 8 programs killed and restarted). Two are simulated: `half-the-crowd-crashes` (500 of 1000 peers, all finished, recovery 457 ms) and `one-slow-source` (40 peers, 16 MiB, five seeds). In the simulated `one-slow-source` the model applies the exact rarest-first rule, which counts every block and chooses among equal blocks by chance. For seeds 1 to 5 the median completion was 75.8, 64.7, 59.6, 64.3, and 60.6 s for random choice (mean 65.0 s), and 71.7, 61.3, 56.6, 64.3, and 55.7 s for exact rarest first (mean 61.9 s), with 164.9 to 294.4 s for sequential choice, measured before and unchanged in its rule. Rarest first was faster in four seeds, equal in one, and about 5 per cent faster on average. Five seeds of one scenario are limited evidence, and the earlier rule of six candidates had shown no gain.

## Limits

The laboratory measures what the adapters and scenarios describe. A criterion holds for the scenarios it names and the programs it runs; it does not prove the absence of defects elsewhere. Simulated results describe the model, and their agreement with real runs is a claim that each run must state.

## Sending

The laboratory tests sending as well as the peer protocol. The file `src/security/sending.c` holds nine attacks against a box and nine against a circle, which are the two victims of the sending security table. Each attack has a name, a short description, its victim, and the function that performs it. Against a box the attacks send a call with another code, callers who want something else, a number other than the one promised, offers that break a rule, good offers with bytes changed, a link for something other than was agreed, a link that sends the taker to its own network, a message without an end, and sixty guests who greet and say nothing. Against a circle they send a call with another code, a member that claims to be another one, a member that claims to be the keeper, a member that becomes another device, devices without a usable address, good devices with bytes changed, more devices than a circle holds, a device that changes 3,000 times, and a message without an end. The circle is described in [[subsystems/Circles]].

The file `src/wire/sending.c` is a second implementation of the codes, places, and check digits of sending, written apart from the engine. The file `src/wire/vectors.c` checks it against the sending group of the published vectors in `packages/conformance/vectors.json`. That check makes 18 judgments: seven codes, six refused codes, two devices, and the commitment, the seal, and the six check digits of one conversation. Running `pssl conformance --only serialization` reports 74 published examples of all groups as fitting, none as not fitting, and two left for other implementations to judge.

The fuzz targets named `invitation` exist in the engine and in the laboratory's own parsers. The engine target is in `fuzz/engine.c` and the own target in `fuzz/own.c`, and the corpus of both is `corpus/invitation`. The adapters `box` and `circle` in `adapters/pudn.json` start the engine's box and circle commands, which are the programs the sending attacks speak to.

The conformance suite holds four tests of sending, named in `src/run/conformance.c`: `invitation` (nobody gives without the code), `commitment` (a number that was not promised ends the conversation), `agreement` (only what was agreed to is taken), and `membership` (no device takes the place of another).

## Shared bandwidth of a proxy

A laboratory proxy shares one bandwidth clock in each direction among all of its connections. Loss, bursts, and the order of bytes stay with each connection. The code does this now. Two connections that each carry 2 MB through a proxy of 2 MB/s finish together in about the time of 4 MB at that rate, not the time of 2 MB. The calibration condition `sockets: two connections share 2 MB/s` measured two connections that each carry 2 MB finishing together in 2.0556 s, against 2.0533 s defined, slack 0.25 s. The plain laboratory run passed 1201 self-test checks and holds 62 calibration conditions, none failing. The remaining laboratory work is recorded in [[handoffs/2026-12-31-shared-proxy-bandwidth]] and [[handoffs/2026-12-31-real-relays]].

## Real relays

The process scenarios `real-relays` (`packages/lab/scenarios/network/real-relays.json`) and `real-relay-failover` (`packages/lab/scenarios/recovery/real-relay-failover.json`) are in the laboratory. `pssl scenario check` accepted both. The scenario `real-relays` starts two real PUDN relays, a hidden producer, and a hidden consumer. Both programs are given both relay addresses. The transfer must complete and the bytes must verify. `pssl run real-relays` passed in 1.88 s, in process mode, with real process evidence. The scenario `real-relay-failover` starts two real relays and stops one of them during the transfer. The transfer must still complete. `pssl run real-relay-failover` passed in 4.89 s. The run started 4 programs. At about 1.88 s a fault stopped one relay. The transfer completed at about 3.52 s with 8388608 bytes. The other relay stayed until the end. The laboratory already starts every relay participant and passes every relay address. These scenarios use that path. These runs were on one computer, and they are not evidence of a physical network. The remaining work is recorded in [[handoffs/2026-12-31-real-relays]].

## Model behaviours

The code does this now. Each name has its own effect.

- `corrupt` still sends a damaged block. A peer that verifies refuses it. The simulated scenario `hostile-corrupt` passed, with 5 events `integrity.refused`.
- `substitute` answers with the content of another block under the asked number. The model marks a substitute answer as the content of another block; it does not carry real bytes. A peer that verifies refuses it. A peer that does not verify can keep it, and the finished copy can differ from the object. The simulated scenario `hostile-substitute` passed. The model marks the answer as the content of another block and keeps the asked number. The run recorded 5 events `integrity.other`.
- `truncate` answers with a block cut short. A peer that checks the length refuses it. A peer that does not verify can keep it. The new simulated scenario `hostile-truncate` passed. The answer is half the block. The run recorded 5 events `integrity.short`.
- `malformed` still sends a frame that breaks the rules. The simulated scenario `hostile-malformed` passed, with 5 events `protocol.not_opened`.
- `replay` sends a sealed frame a second time, with the count already used. The receiver ends the line as out of order. The first answer of a replay source is the block itself. The simulated scenario `hostile-replay` passed. The first block answer is kept, and a later answer repeats the earlier count. The run recorded 5 events `protocol.out_of_order`.
- `false-offer` still claims every block and answers empty. The simulated scenario `hostile-false-offer` passed. It still claims every block and answers empty.
- `sybil` still gives many names one address. It no longer answers empty on purpose, and it no longer claims blocks it does not have. The simulated scenario `sybil-crowd` passed. `sim_transfer_completed` was 10. Sybil no longer answers empty on purpose and no longer claims blocks it does not have. Many names still share one address.

The simulated scenario `corrupt-relay` passed. The plain laboratory run passed 1201 checks with 0 failed, and 62 calibration conditions with 0 not as defined. The self test identity case still uses substitute with a peer that does not verify, and that case passed. These are simulated runs, not real programs and not a physical network. These are model behaviours. They are not a measurement of real programs. The remaining work is recorded in [[handoffs/2026-12-31-model-behaviours]].

## Address translation

The code does this now. A hidden real program listens on an inside port. A translator listens on the outside port and closes every connection that arrives there. The program can still open a connection to a relay. Other programs are not given the inside port. The laboratory connects to the inside port for its own checks, to read a descriptor and to ask for what must not be given.

The outside connection is accepted and then closed. The check reads that close. A connect alone succeeds.

This is address translation on one computer. It is not a home router and not a physical network.

The process scenario `real-translated` passed in 1.57 s. The transfer completed. `sim_translation_refused` was 2. The check `translated` passed: each outside port closed without an answer while the inside port answered. `real-relay` passed in 1.47 s and `real-relay-returns` passed in 12.63 s with the same translation on the hidden producer. The plain laboratory run passed 1201 checks with 0 failed, and 62 calibration conditions with 0 not as defined.

The remaining work is recorded in [[handoffs/2026-12-31-address-translation]].

## Simulated circles

The code does this now. A logical scenario may use the topology circle, one keeper, and members. It needs no producer. Joins and lists cross a line with the delay and loss of the scenario. A lost message is sent again after 1 s. A member that joins with the circle is added, and every member learns the list. A member that uses another code is refused. A circle holds at most 32 devices, the keeper included. The metrics are `sim_circle_members` and `sim_circle_refused`.

`pssl scenario check` accepted the four scenarios. The simulated scenario `circle-meet` passed: 3 members learned the list and 0 joins were refused. The simulated scenario `circle-wrong-code` passed: 2 members learned the list and 1 join was refused. The simulated scenario `circle-loss` passed with loss 0.2: 3 members learned the list and 0 joins were refused. The run did not record how many messages were lost. The simulated scenario `circle-full` passed: 31 members learned the list and 1 join was refused.

The plain laboratory run passed 1201 checks with 0 failed, and 62 calibration conditions with 0 not as defined.

This is a model. No socket was opened and no PUDN program ran. The remaining work is recorded in [[handoffs/2026-12-31-simulated-circles]].

## An hour of real programs

The code does this now. A process scenario in the category long-running keeps its programs until the timeout, even after the fetches have finished. A process run of another category ends when every fetch has finished.

The scenario `real-hour` exists. `pssl scenario check` accepted it as process tier 4. It starts one real producer and one real consumer, with a timeout of one hour. The transfer must complete, and the programs must stay within their limits for the hour.

`pssl run real-hour` started at 2027-01-01T01:30:24Z and ended at 2027-01-01T02:30:25Z. The command ran for 3601043 ms and exited 0. Verdict: passed. Fidelity: process. Category: long-running. Seed: 1. Fingerprint: `ba7f09bc85522865718966fc1199bab8b0d05ae67eb499809acdd71bd6a248bf`. Trace: `e56f5b21e4461585d700357fa356a03b2712a1220a62b7f86c2700f18a0e270c`.

Checks that passed, all real process: authorized (4 requests without a right, 0 served, 0 programs did not answer); expect `sim_transfer_completed` (measured 1, wanted at least 1); verified-only (0 spoiled answers, 0 finished copies hold one); identity (1 copy compared byte for byte, 0 differ); recovers (1 of 1 participants have the object); within-limits (0 programs ended for using more than allowed); stays-alive (0 programs crashed); leaves-nothing (0 programs still ran after the end, 0 ports still answered, 0 programs had left their group).

Metrics: 2 participants, 2 programs, 0 restarts, 0 failures, 1 transfer completed, 2097152 verified bytes, transfer duration 254.386 ms, process CPU 2.98407 seconds, memory 2916352 bytes, 7 file descriptors, 0 integrity failures, 0 resource limit violations.

The report says all programs ran on one computer. Lines between them were imitated by the laboratory, so this is no measurement of a physical network. This is one computer, not a physical network.

The remaining work is recorded in [[handoffs/2026-12-31-hour-of-real-programs]].

## Report honesty

The code does this now. Laboratory reports now name the tree as clean, changed, or unknown. The laboratory finds the repository above the adapters folder, the same way it finds the commit. It asks git for the status of that repository. Clean means git printed nothing. Changed means git printed a difference, including untracked files that git does not ignore. Unknown means git could not be asked, or the folder is not a repository. A made-up repository that git cannot read is reported as unknown.

The digest of the program stays the digest of that program. When the adapter names a file the program runs, the report records that file as script. If there is no such file, script is none. A change in the script alone then changes the report. A replay notes when the script is another one than in the first run.

The plain laboratory run passed 1208 self-test checks with 0 failed, and 62 calibration conditions with 0 not as defined.

The remaining work is recorded in [[handoffs/2026-12-31-report-honesty]].

## Laboratory signatures

The code does this now. The laboratory checks Ed25519 itself. It does not link PUDN code. SHA-512 and Ed25519 verification are in `packages/lab/src/crypto/`.

A signed descriptor is accepted only when its publisher signature fits the signed text in `packages/conformance/SPECIFICATION.md`: `PUDN-SIG-V1`, `portable-v1`, name, size, block, root, files, publisher key. Text fields are length-prefixed.

The published signed descriptor `a folder, signed` is accepted. `a signature over another name` and `a signature over another type` are refused. A key without a signature is still refused.

The laboratory takes a channel notice only when its layout, its rules, and its signature fit. The signed bytes are `PUDN-NOTICE-V1|` followed by the notice body. A signature whose S is not below the order of the group is refused.

The layout is the one in `packages/conformance/SPECIFICATION.md`: kind, key, number, issued, expires, root, meta, bytes, files, object name of at most 255 bytes, channel name of at most 64 bytes, signature of 64 bytes. Numbers go up to 2^53-1. Text is UTF-8 without a zero byte. The key is not all zeros.

Kind 1 names and describes an object, must expire after it was issued, and may last at most 366 days. Kind 2 names an object that was taken back and nothing else. Kind 3 ends the channel and names no object. A withdrawn or ended notice has no expiry, no meta, no size, no files, and no object name.

The published vectors were checked: 110 fit, 0 wrong, 0 open. The 14 published bad notices that were open before are refused now: a kind nobody knows; number 0; a number that is too large; current for ever; current for too long; over before it began; current without an object; current without a name; current without files; withdrawn with an end; ended with an object; text that is no text; a zero inside of text; a channel name that is too long.

The self test holds the SHA-512 digest of `abc` and the RFC 8032 empty-message signature, and refuses that signature after one bit is changed.

The plain laboratory run passed 1213 checks with 0 failed, and 62 calibration conditions with 0 not as defined. The address sanitizer build ran 1213 checks with 0 failed. The undefined sanitizer build ran 1213 checks with 0 failed.

`real-hour` passed. That run belongs to [[handoffs/2026-12-31-hour-of-real-programs]]. This is one computer, not a physical network. GitHub Laboratory on dev stays red until a push.

The remaining work is recorded in [[handoffs/2026-12-31-laboratory-signatures]].

## Measured delay of a real line

The code does this now. A proxy remembers when it read each piece of a stream. When that piece has been written on, the proxy adds the time from the read to the write. The report of real programs prints `sim_network_latency` as the mean of those measured times. The model keeps the planned delay, because a simulated line has no clock of its own.

On a line of 150 ms, `pssl run real-latency-150` passed and printed `sim_network_latency` 150.613 ms. Before this change the same scenario printed 150 ms, which was the planned delay.

The calibration condition `sockets: measured delay without conditions` measured 0.0173 ms, against 0 ms defined, slack 5 ms. The condition `sockets: measured delay of a 15 ms line` measured 16.032 ms, against 15 ms defined, slack 5 ms. The plain laboratory run passed 1213 checks with 0 failed, and 64 calibration conditions with 0 not as defined. The address sanitizer build ran 1213 checks with 0 failed. The undefined sanitizer build ran 1213 checks with 0 failed. Local tier 1 passed.

The measured delay covers only the bytes that went through the proxy. On macOS, when a run places proxies, programs may connect only to the ports they were given. Linux without a network of its own cannot apply that restriction. That restriction belongs to [[handoffs/2026-12-31-proxy-bypass]].

The remaining work is recorded in [[handoffs/2026-12-31-measured-delay]].

## Peers stay on the imitated lines

The code does this now. A program tells another its own listen port. When a third program passes that port on, the next connection could go to the real port and miss the proxy.

When a run places proxies between programs, each program on macOS is started so that it may connect only to the ports the laboratory named for it: the proxy ports of the peers, relays, and directories it was given, and the gateway of its own daemon once that port is known. A connection to another program's real port then fails, and the program keeps the address from the link.

The self test `a program connects only to the ports it was given` reached the allowed port and was refused the other. The plain laboratory run passed 1217 checks with 0 failed, and 64 calibration conditions with 0 not as defined.

A delayed run of one producer and two consumers on this computer passed. Both consumers finished. `sim_network_latency` was 150.623 ms. The connections watched during the run went to the proxy ports. No connection went to a real listen port of another program. The report says programs could connect only to the ports they were given.

Linux without a network of its own cannot apply that restriction here. The bypass stays open there until a network namespace is available. This is one computer, not a physical network.

The remaining work is recorded in [[handoffs/2026-12-31-proxy-bypass]].

## A full disk for real programs

The code does this now. A logical participant may have `storage.capacity`. The model then refuses a further block when the next block would pass that capacity. The fault `fill-storage` marks the disk of a model as full.

A real program writes files of its own. Filling the disk of the computer would harm the computer. The laboratory does not fill the host disk.

When a real participant has `storage.capacity`, or a `fill-storage` fault names its group, the laboratory gives that participant a volume of its own, smaller than the host disk. The output folder of the participant is on that volume.

On macOS the volume is a disk image. On a system that cannot make such a volume without filling the host disk, the fault stays reported as having no counterpart.

The size of the volume:
- When `storage.capacity` is set, the volume holds that many bytes, rounded up to a size the system accepts, and at least 8 MiB.
- When only `fill-storage` names the group, the volume holds twice the object and 1 MiB more, so a retry can write the object again after a partial copy was left and the filler is removed.

When `fill-storage` begins, the laboratory writes filler onto the volume until a write fails because the volume is full. When the fault ends, or `allow-storage` is given, the filler is removed. `allow-storage` also ends `fill-storage`.

The self test `a volume of its own fills and empties` wrote a small file, filled the volume, was refused a further write, removed the filler, and wrote again. The plain laboratory run passed 1224 checks with 0 failed, and 64 calibration conditions with 0 not as defined. The address sanitizer build ran 1224 checks with 0 failed. The undefined sanitizer build ran 1224 checks with 0 failed. Local tier 1 passed.

`pssl run real-full-disk` passed. One producer and two consumers ran. The cramped consumer had a capacity of 8 MiB and the object was 16 MiB. `sim_transfer_completed` was 1. The finished copy was the object. The report says a participant wrote on a volume of its own.

`pssl run real-fill-disk` filled the consumer volume during the transfer and then removed the filler. After the volume held twice the object and 1 MiB more, eight runs passed. Earlier runs with a smaller volume sometimes failed, because a retry met the partial copy that the full disk had left. This is one computer, not a physical network.

Linux cannot make such a volume here. The fault stays reported as having no counterpart there.

Rejected: filling the host disk; a file-size limit of the process, which limits one file and not the disk; pretending the disk is full by refusing writes in the laboratory, because the program would not meet a full disk.

The remaining work is recorded in [[handoffs/2026-12-31-full-disk]].

## Referenced by

- [[src/_MOC]]
- [[grammar/c]]
- [[subsystems/Circles]]
- [[handoffs/2026-12-31-shared-proxy-bandwidth]]
- [[handoffs/2026-12-31-real-relays]]
- [[handoffs/2026-12-31-model-behaviours]]
- [[handoffs/2026-12-31-address-translation]]
- [[handoffs/2026-12-31-simulated-circles]]
- [[handoffs/2026-12-31-hour-of-real-programs]]
- [[handoffs/2026-12-31-report-honesty]]
- [[handoffs/2026-12-31-laboratory-signatures]]
- [[handoffs/2026-12-31-measured-delay]]
- [[handoffs/2026-12-31-proxy-bypass]]
- [[handoffs/2026-12-31-full-disk]]
