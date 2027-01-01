---
type: module
package: packages/sdk
tags: [module, sdk, sending, c11, javascript, pudu]
aliases: [Global Sending, Drops]
---

# PudnSdk.Sending

Sending lets anyone send files to anyone, over the internet or within a local network, in either direction. One sender may give to many receivers, and many senders may give to one receiver. A sender may give to a contact met before, to a code read aloud or typed, to a link, or to a device of a circle ([[subsystems/Circles]]). A local network is only a faster path, which the engine chooses by itself.

The mechanism is implemented in four places: the C engine in `packages/sdk/native/pudn_sdk/src/` (`talk.c`, `drop.c`, `drop.h`, `invite.c`, `courier.c`, `cli_send.c`, `circle.c`, `circle.h`), the Pudu module `packages/sdk/src/PudnSdk/Sending.pudu`, the JavaScript peer code in `packages/sdk/js/src/peer/sending/`, and the JavaScript session and format code in `packages/sdk/js/src/session/sending.js` and `packages/sdk/js/src/format/invite/`.

## Codes and links

A code has either 12 or 26 symbols. Each symbol is one of 32 characters, the digits and the letters without I, L, O, and U, which are easily taken for other characters. The last symbol is a check symbol computed from the others, so a mistyped code is refused before anything is sent. `packages/conformance/vectors.json` holds a sending group that fixes the accepted and refused spellings: a code typed with spaces, hyphens, or lowercase letters is read as the same code, while a wrong symbol, a missing symbol, two swapped symbols, a symbol outside the alphabet, an empty text, and a link without a code are refused.

A code is turned into the meeting place by PBKDF2 with HMAC-SHA256 and 600000 rounds, using the salt `PUDN-DROP-V1`. The stretching is a function in the core accelerator, so a short code is expensive to try in bulk. A link has the form `pudn://drop/v1/CODE` and may carry `name`, `relay`, and `peer` parameters. The same code may also appear behind a web address after a fragment, as the vectors show.

## The conversation

A send is a conversation between a giver and a taker over a line that both ends have proved on the same meeting place. Each message carries a field `say`. The caller greets with `hello`, states whether it gives or takes, and commits to a number. The host answers `welcome` with its own number. The caller shows its number as `number`, and the host checks it against the commitment. The giver makes an `offer` that lists what there is.

The taker answers with `yes`, or with a refusal. `no` means that the person declined; `refused` means that the device declined, and gives a reason. While a person decides, the taker says `wait` every five seconds. After 20 seconds of silence the line counts as broken, and a person has ten minutes to answer an offer. Only after a `yes` are the `links` given, and the taker follows them as it follows any other link. The taker says `moving` about once a second while bytes go, and `done` at the end, so that the giver can show progress.

Both ends derive six check digits from the two numbers and the keys of the line. The digits are the same at both ends only when nobody stands between them. The digits are shown so that the people involved can compare them in person or by another channel.

## Seals and digests

Each offered item carries a seal computed over its root and metadata, so the offer is bound to the link that follows it. A yes covers the items of the offer that was shown, each bound to its own seal. Each item also carries a digest of its name, its total bytes, and its number of files. The engine keeps that digest with the object, also across a restart, and checks it against the descriptor before the first block is asked for. A file name that carries a hidden mark is refused when it is sent.

## Settings of a drop

A drop has its own settings, which are separate from the digest of an item. The number of people is `uses`, where 0 means any number. The lifetime is one hour by default and at most 366 days, where 0 means without end. `confirm` asks the giver before anything is shown. `remember` keeps the contact, and the download folder sets where items are taken. `takeAll` with `mostBytes` takes without asking up to that size; a limit that cannot be read is refused. In JavaScript the last pair is `takeUpTo`. Without it, or with 0, the person is asked, and `Infinity` means any size.

## Drop codes, marks, and places

A drop is found by its identifier or by its code in any writing, with or without dashes, in lower case, or as a link. Devices of a circle that share a name carry a mark, which the Pudu field `Device.mark` and the field `Drop.selfMark` report; the JavaScript fields are `Device.mark` and `Circle.mark`. The count of present devices with no path from this device is `Drop.unreachable`. The JavaScript function `removeLocation(blob)` in the format module returns a photograph or a film without the place where it was taken. It reads JPEG, HEIC, AVIF, TIFF, PNG, WebP, MP4, and QuickTime, and it keeps the size, the orientation, and everything else. It removes the place from the camera tags, from the same facts written as text, and from the location boxes of a film, including the film inside a photograph where one exists. It looks through at most 256 MiB of each part it examines, which is a whole photograph or the describing part of a film. It returns null when it has read what it can check and found no place. It throws a PudnFormatError for other formats, for parts above the limit, for broken files, and for a PNG with compressed text. It also throws for a film with a track that is known to record positions. Subtitle tracks and tracks of an unknown kind are not recognised as places, so null is no proof for such a film. The example page in `examples/devices` calls the function for the chosen files. It tells how many of them name the place where they were taken, and it leaves the place out unless the person unticks the box. It also says when a chosen file could not be checked, and it waits for another tap before anything is sent. The engine does the same work for the command line and the desktop application. It finds the place in the formats that `removeLocation` reads (JPEG, HEIC, AVIF, TIFF, PNG, WebP, MP4, and QuickTime). The file on disk never changes and no copy is made. The engine keeps the changed bytes in a list at `descriptors/<id>.edits` in the state folder and lays that list over the file on each read. If the list is lost, the block digests do not match and nothing is served. The `location` option of an object chooses the behaviour: `PUDN_LOCATION_KEEP` (the default) keeps the place, `PUDN_LOCATION_REMOVE` stops the object with an error at a file that cannot be checked, and `PUDN_LOCATION_TRY` shares such a file and counts it. The Pudu type `Location` offers the same three choices as `KeepLocation`, `LeaveOut`, and `LeaveOutIfKnown`, with `KeepLocation` as the default. The counts `cleanedFiles` and `uncheckedFiles` report the result. The command line leaves the place out by default (see the package README), and the desktop application does so for what is shared from then on.

## Contacts and trust

A contact keeps the name, the pair secret, which of the two standing places each side hosts, the trusted flag, the relays of the other side, and the relays lent to us. The name is first the one the other person gave, and the person here may change it. A contact that is not trusted makes the person here be asked before anything that contact sends is taken. A standing place keeps one meeting identity, so a relay can recognise a returning contact over time. The command line refuses a name that several contacts share and asks for the id.

## Relays

The rules below concern the device that is told of a relay. A relay named by somebody else is dialled only when the resolved address is public and is not on a network this device is attached to. The directory is not asked at host names that others told. A relay that others name never leads into the local network, neither by its name nor by an address on that network, and such a relay stays marked after a restart. Relays that the person here names are not limited in this way.

## Commands and calls

The command line has six commands: `pudn send <file-or-folder>... [--to CODE|LINK|DEVICE|CONTACT] [--note TEXT] [--remember] [--confirm] [--detach]`, `pudn receive [CODE|LINK] [--to DIR] [--remember] [--yes] [--box]`, `pudn contacts [NAME|ID] [--name N] [--trust|--ask] [--forget]`, `pudn name <text>`, `pudn circle [CODE|LINK] [--to DIR] [--yes] [--detach]`, and `pudn drops [ID|CODE] [--close] [--remove DEVICE]`. A receive with `--box` stays open for several senders. A circle opens a set of devices that see each other; `pudn send --to` names one of them by its identifier or name. It reads a code as a code and an identifier as an identifier before it tries any name, and it refuses a name that a contact and a device share. The drop actions include remove. Only the keeper removes a device, by `POST /drops/remove` with `drop` and `device`.

The Pudu module `PudnSdk.Sending` defines the types `Item`, `Guest`, `Drop`, `Contact`, `Device`, `DeviceKind`, `Board`, `Sent`, `Gift`, `Terms`, `Answer`, and `Action`, with the actions `Gather`, `Join`, `Describe`, and `Remove`, and the functions that build the requests the engine reads. `Sending.Remove(drop, device)` is built by the factory `requestFor`. Circles are described in [[subsystems/Circles]]. The C ABI carries the calls `pudn_session_drop` and `pudn_session_drops_json`, which are declared in `pudn_sdk.h` at ABI 7. The JavaScript package sends from pages and programs. The JavaScript session removes a device with `sending.remove(drop, device)`, and a page circle removes with `circle.remove(device)`. The example `packages/sdk/js/examples/send.html` is a page for phones that gives and receives, and `packages/sdk/js/examples/devices/` keeps or joins a circle of devices in any browser.

## Limits

Two people need a relay, a directory, or a shared network to meet. A browser page can meet only through a relay, and it has no contacts. What is sent stays shared by the sender's session afterwards: the object stays shared, also after a restart, until its owner removes or pauses it. The feature has been tested on one machine with local relays. It has not been tested on real phones or across real networks.

## Evidence

The codes, places, commitments, check digits, and seals are fixed by the sending group of `packages/conformance/vectors.json`. The engine is held to that group for codes and places, and the JavaScript package is held to all of them.

## Referenced by

- [[src/PudnSdk]]
- [[subsystems/Circles]]
- [[domain/Drop]]
- [[domain/Contact]]
- [[decisions/ADR-0005-sending-by-code]]
- [[handoffs/2026-12-31-native-unreachable]]
