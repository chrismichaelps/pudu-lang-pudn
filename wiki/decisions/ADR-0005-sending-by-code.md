---
type: adr
status: ACCEPTED
tags: [adr, sending]
aliases: [Sending by code]
---

# ADR-0005: Sending by code

## Status

Accepted. Implemented in `packages/sdk/native/pudn_sdk/src/` and described in [[src/PudnSdk/Sending]].

## Context

Anyone should be able to send to anyone, over the internet or a local network, without first exchanging keys or accounts. The receiver must be able to receive a short piece of text, read aloud or typed, and both sides must be sure that nobody stands between them. The text must be short enough to type and long enough to resist guessing while the offer is open.

## Decision

A send is started with a code of 12 or 26 symbols from a 32-symbol alphabet with a check symbol. The code is stretched by PBKDF2-SHA256 with 600000 rounds and the salt `PUDN-DROP-V1` to a meeting place. Both ends find the place, and the conversation over the line that they meet on carries a commitment: the caller commits to its number before the host shows its own, and the caller then shows the number it committed to. Six check digits, derived from both numbers and the line keys, let the people involved confirm that no one is in between. Each offered item carries a seal bound to its own link, and a yes covers the items of the offer that was shown, each with its own seal.

## Reasoning

The stretching makes a short code expensive to try in bulk, which is the reason a short code is acceptable at all. The commitment means a party cannot choose its number after seeing the other side's, so a man in the middle cannot pick a number that matches the digits. The check digits make the protection visible to people, not only to the program. The seals keep a receiver from taking more than was offered. The alphabet drops four letters that look like digits.

## Alternatives set aside

A long random secret alone was set aside because people cannot read or type it reliably. A public directory of names was set aside because it would make names a point of trust that nobody controls. A bare link with no proof was set aside because a link cannot show that the one who holds it is the one meant to receive. The reasons in this section were written down afterwards from the code and its comments; they were not recorded when the decision was made. The stretching in the core library was added so that a short code is not the weakest part of the design; see the core entry in [[CHANGELOG]].

## Consequences

Sending depends on a meeting place that both ends can reach through a relay, a directory, or a shared network. A browser page meets only through a relay. The code is only as strong as its length and its stretching allow. An attacker who learns a code before its receiver is protected only by the check digits being compared; this page does not claim a further limit on guessing. The feature has been tested on one machine with local relays only.

## Evidence

The codes, places, commitments, check digits, and seals are fixed by the sending group of `packages/conformance/vectors.json`. The engine is held to that group for codes and places, and the JavaScript package is held to all of them.

## Referenced by

- [[decisions/_MOC]]
- [[src/PudnSdk/Sending]]
