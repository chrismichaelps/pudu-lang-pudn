---
type: handoff
date: 2026-12-31
status: IN_PROGRESS
tags: [handoff]
---

# Handoff — Circle member removal (2026-12-31)

## Done

- Removal is in the engine, JavaScript, Pudu, command line, and desktop.
- Local tests: `drop_test` 2578 checks, circle tests 9 passed, SDK Pudu 77 held, desktop Pudu 48 held, frontend 22 passed.

## Decided

- A visit identifier is new on every visit, and the circle link is what admits a device, so refusing one identifier cannot remove a member. The removed device can join again with the same link.
- Only the keeper removes a device, by `POST /drops/remove` with `drop` and `device`.
- Removal makes a new circle code and link, tells the members who stay the new link with the message `say again`, closes the removed line, and the old link admits nobody.
- A member who was not connected does not learn the new link. A person must give that member the new link.
- The JavaScript session uses `sending.remove(drop, device)`. A page circle uses `circle.remove(device)`. Pudu uses `Sending.Remove(drop, device)`, built by the factory `requestFor`. The command line is `pudn drops ID --remove DEVICE`. The desktop people list shows Remove for a device of a circle this app keeps.
- Rejected: banning a visit identifier; closing the whole circle and asking every person to start again when only one member must leave.

## Open

- Push only when asked, then recheck Laboratory, Security, and CodeQL.
- Instrument laboratory builds not rerun.

## Exact next action

Wait for a push request, and do not mark the wider work finished.

## Links

[[subsystems/Circles]] · [[src/PudnSdk]] · [[src/PudnDesktop]] · [[src/PudnLab]] · [[grammar/c]] · [[grammar/pudu]]

## Referenced by

- [[00-INDEX]]
