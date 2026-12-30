---
type: subsystem
tags: [subsystem, sending, circle, sdk]
aliases: [Circles, Device Circles]
---

# Circles

A circle is a set of devices that see each other wherever they are. It is the part of sending that keeps devices in one list, so that a device can send to any other member. The circle is implemented in `packages/sdk/native/pudn_sdk/src/circle.c` and `circle.h`, and in the conversation of `talk.c`. The JavaScript form is `packages/sdk/js/src/peer/sending/circle.js`.

## Keeper and members

One device keeps the circle. It opens an invitation with a code of the long form, and other devices join with that code or with a link that carries `circle=1`. The keeper holds the list in a drop of the meet way, which keeps devices where a single send keeps guests. A member announces itself with its kind, name, and address. The keeper answers after each change with the whole list of the other devices, so every member learns who is present.

The identifier of a device is the first 16 hexadecimal digits of the SHA-256 digest of `PUDN-DEVICE-V1|` followed by the code of the device's own address. The keeper refuses an identifier that another line already holds, and its own. The address is an invitation to an inbox that lasts for one visit. The keeper closes its inbox however the circle ends, and inboxes are left out of saved drops. A device asks the person before it joins a circle from a link.

## Presence

Both ends say `here` every five seconds. A line silent for 20 seconds is taken as gone, and the keeper then removes the device from its list. A circle holds at most 32 devices, the keeper included. The device kinds shown are phone, tablet, laptop, computer, and server, and any other kind appears as device.

## Sending inside a circle

Sending from one member to another uses the conversation described in [[src/PudnSdk/Sending]]. What is sent goes directly from device to device and is encrypted end to end. It never passes through the keeper. A relay may carry the encrypted bytes. The receiving person is asked before anything is taken, unless a limit or the flag `--yes` allows it. A relay named by another device is used only where that is allowed.

## Marks and reachability

When several devices share a name, each carries a mark made of the first four characters of its identifier in capitals. The mark is shown the same way on every screen and helps to choose a device. It proves nothing about identity; only the check digits do. A circle also counts the devices that are present but to which nothing leads from here. That count is reported as unreachable. A session counts a device this way only when it holds no allowed address of that device, no relay of its own, and no discovery on the local network. A web page needs a shared relay to reach any device. A keeper that shares no relay with a member sends that member only the number of such devices, so that the member knows how many it cannot reach. The JavaScript keeper sends that number; the native engine reads it and does not send it.

## Trust

Encryption end to end protects what is sent against the relay and against anybody outside the circle. It does not protect against the members. The keeper hands out the addresses, and every member learns them, so the devices of a circle must trust each other. A dishonest keeper or member could wait in the place of another device. Only comparing the six check digits on the two screens reveals it. A circle is therefore for one's own devices and for people one trusts; for strangers, a single code is the right tool.

## Limits

Whoever holds the link of a circle sees its devices and can send to them. There is no way yet to remove a single member, so a leaked link requires a new circle. The list lasts while the keeper is present and returns with the keeper, so a computer that is always on is the best keeper. Inboxes are left out when drops are saved, and they close with their circle. Names are chosen by each device; the six check digits of the conversation are what shows who is present. By default a page keeps received files in memory (the `MemoryStore` of the JavaScript package), and a page on a phone takes part only while it is open. A photograph taken with the phone's picker keeps its location data unless the picker removes it.

The circle has been tested on one computer with a local relay, with the engine, the pages, and a simulated phone. It has not been tested on real phones or across real networks.

## Referenced by

- [[subsystems/_MOC]]
- [[src/PudnSdk/Sending]]
- [[src/PudnSdk]]
