---
type: domain
tags: [domain, sending]
aliases: [Contact, Standing Place]
---

# Contact

A contact is a person met before by sending. A contact keeps the name, the pair secret, which of the two standing places each side hosts, a trusted flag, the relays of the other side, and the relays lent to us. The name is first the one the other person gave, and the person here may change it. The engine holds at most 128 contacts, and a name holds at most 64 bytes (`DROP_NAME_BYTES` is 65, counting the closing zero).

A contact that is not trusted makes the person here be asked before anything that contact sends is taken. A standing place keeps one meeting identity, so a relay can recognise a returning contact over time. Names are not unique, so the command line refuses a name that several contacts share and asks for the id.

In `packages/sdk/native/pudn_sdk/src/drop.h` a contact is `sdk_contact`. The Pudu type is `Contact = { id, name, trusted }` in `PudnSdk.Sending`. Contacts are changed with `pudn contacts` and `pudn contacts --forget`.

See [[src/PudnSdk/Sending]] and [[domain/Drop]].

## Referenced by

- [[domain/_MOC]]
- [[src/PudnSdk/Sending]]
