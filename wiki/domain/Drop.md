---
type: domain
tags: [domain, sending]
aliases: [Drop, Sending Drop]
---

# Drop

A drop is a place that is opened for sending, or a call to one. It ends after its number of uses, when its time is over, or when it is closed. In the engine a drop is the structure `sdk_drop` in `packages/sdk/native/pudn_sdk/src/drop.h`. A code invitation is a drop with one use by default; a box is a drop that stays open for several senders. A circle is a drop of the meet way, which keeps a list of devices in place of guests (see [[subsystems/Circles]]).

A drop has a meeting place, which both ends derive from the same secret and find as they find an object. It keeps a list of guests, one for each conversation held there. `DROP_FOREVER` marks an unlimited number of uses, and an expiry of 0 marks a drop without an end.

The engine bounds each drop. It keeps at most 32 items, at most 16 guests kept for viewing (the oldest that have ended make room), at most 48 conversations at once in one session, and at most 256 live drops. A name holds at most 64 bytes and a note 4000 bytes; the constants `DROP_NAME_BYTES` 65 and `DROP_NOTE_BYTES` 4001 count the closing zero.

The drop lock guards every field and is taken before the session lock. The lists are written to the state folder, and the command line and the JavaScript package read them through `pudn_session_drops_json`.

See [[src/PudnSdk/Sending]] for the conversation and [[domain/Contact]] for the people a drop may name.

## Referenced by

- [[domain/_MOC]]
- [[src/PudnSdk/Sending]]
