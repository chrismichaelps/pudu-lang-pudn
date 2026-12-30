# PUDN protocol specification

This document describes the wire and link formats of PUDN as implemented in this repository. It is written so that a peer can be built from it, and the file `peer.py` in this folder is such a peer. Where a value is given, the value is taken from the code named beside it. All integers are big-endian unless noted.

## Links

A link has the form `pudn://v1/<object id>?root=<root>`, followed by optional parameters `meta`, `name`, `peer`, `relay`, and `web`. The object id is `pudn:obj:v1:sha256-v1:<root>`, and the `root` parameter repeats the root. The parser, in `packages/player/native/pudn_player/src/link.c`, refuses a link whose object id and root disagree. A repeated `root` or `meta` is an error. The `meta` parameter is the SHA-256 digest of the exact descriptor bytes, in lowercase hexadecimal. Parameters are percent-encoded. Unknown parameters are ignored, and so are malformed `name`, `peer`, `relay` and `web` values. Entries past a limit are ignored: a link uses at most 8 `peer` entries, 4 `relay` entries and 4 `web` entries. An endpoint is written `host:port` or `[ipv6]:port`.

A `web` parameter holds an http or https address of at most 255 bytes. It has no user name and no fragment. An address that ends in `/` is the folder of the object's paths. Any other address is the only file of the object. The descriptor of a web object lies beside it, with `.pudn` added to the name, so the folder `https://files.example/show/` has the descriptor `https://files.example/show.pudn`. The server must support byte ranges, except when a whole file is requested. Every block and the descriptor are checked against the link as if they came from a peer. The engine refuses web servers on this machine or on a private network unless the session is local only. HTTPS certificates are checked by the system TLS library.

## Descriptors

A descriptor is strict JSON. The top-level fields are `formatVersion`, `protocolVersion`, `objectId`, `merkleRoot`, `name`, `totalSize`, `blockSize`, `blockCount`, `files`, and `blocks`. Both `formatVersion` and `protocolVersion` are 1. Each entry of `files` has the fields `index`, `path`, `offset`, `length`, `kind`, `mimeType`, and `container`. Each entry of `blocks` has the fields `index`, `offset`, `length`, and `digestHex`.

A signed descriptor adds `publisherKeyHex` and `signatureHex`, which hold an Ed25519 public key and signature. A descriptor with only one of the two is refused. The files are joined in order and cut into blocks of `blockSize` bytes, and the last block may be shorter. An empty object has one block of length 0. The offsets have no gaps, and the lengths add up to `totalSize`. A block is at most 4 MiB, and a descriptor is at most 16 MiB. A descriptor holds at most 512 files and 65536 blocks. A member given twice is refused, and so is any text after the end of the object.

A path is relative and uses `/` as its separator. It has no empty part, no `.` or `..` part, no backslash, no control character, and no drive letter. No path may equal another path, and no path may be the folder of another. The `name` field is a single path part. The parser is in `packages/player/native/pudn_player/src/descriptor.c`.

## Block verification

Each block is hashed with SHA-256. The leaf of the Merkle tree for a block is the SHA-256 digest of byte 0, the text `PUDN-LEAF-V1|`, and the block digest in lowercase hexadecimal text. A pair of nodes is hashed as the SHA-256 digest of byte 1, the text `PUDN-NODE-V1|`, the left digest in hexadecimal, the character `|`, and the right digest in hexadecimal. An odd node is carried up unchanged. The result must equal the `merkleRoot` of the descriptor, which is the root of the link. The vectors in `vectors.json` give worked values.

## Handshake

Each side sends a hello of 72 bytes. The client sends its hello first, and the server replies with its own. A hello consists of the magic `PSW2` (4 bytes), the capability bits as a 32-bit integer (4 bytes), the X25519 public key (32 bytes), and a proof (32 bytes). The code is in `packages/player/native/pudn_player/src/secure_wire.c`.

The link key is the SHA-256 digest of `PUDN-LINK-V1|` followed by the root in hexadecimal. The client proof is HMAC-SHA256 under the link key, computed over the label `client..` and the first 40 bytes of the client hello. The server proof is HMAC-SHA256 under the link key, computed over the label `server..`, the client hello, and the first 40 bytes of the server hello. The server tries the roots of the objects it holds and closes the connection without an answer when none matches. The session salt is HMAC-SHA256 under the link key over the label `session.` and both hellos. Session keys are derived with HKDF-SHA256 from the X25519 shared secret, used as input, with the salt just described. Each key is 32 bytes. The info string `pudn-c2s-key` derives the key for frames from client to server, and `pudn-s2c-key` derives the key for frames from server to client. An all-zero shared secret is refused.

A peer that speaks `PSW1` cannot connect to a peer that speaks `PSW2`. There is no fallback.

After the handshake, a session serves only the object whose link was proven. Requests about any other object are answered as not held.

## Frames

Each frame after the handshake is sealed with ChaCha20-Poly1305. The frame on the wire is a 4-byte length of the ciphertext, followed by a 6-byte header, followed by the ciphertext. The ciphertext length includes the 16-byte authentication tag. The header holds the kind (1 byte), the flags (1 byte), and the length of the plain body before compression (4 bytes). The 6 header bytes are the additional data for the seal. The nonce is 4 zero bytes followed by an 8-byte little-endian counter, which starts at zero for each direction. A frame that does not open ends the connection. The reference implementation is `peer.py` in this folder.

Flag 1 means that the plain body was compressed, as described below. All other flags are 0. A frame with a flag bit that is not defined, or with flag 1 when compression was not agreed, is refused with an integrity error, and the reader returns that error to its caller, which ends the exchange (`secure_wire.c`).

## Messages

The kinds of frame are listed in the following table. Each request is answered by a frame of the kind shown in the last column, and answers come in the order of the requests. An empty answer means that the peer does not hold what was asked.

| Kind | Name | Request | Answer |
| --- | --- | --- | --- |
| 1 | HAVE | block digest, 64 hex characters | one byte, 1 or 0 |
| 2 | GETB | block digest | kind 3 with the block, or empty |
| 3 | BLOCK | sent as the answer to GETB | the block bytes |
| 4 | PEX | object key | addresses separated by commas |
| 5 | REG | own `host:port`; only the port is believed | one byte |
| 6 | BYE | empty | none |
| 7 | DESC | object key | parts: one byte (1 when more follow) and up to 12288 bytes; an empty answer when unknown |
| 8 | MAP | object key | one bit per block, lowest bit first |
| 10 | NOTE | a channel mark of 16 bytes, then the caller's best notice or nothing | the same form: the mark, then the best notice of the other side, or nothing |

An object key is the root in 64 hexadecimal characters. When both sides set the block map capability and the link has `meta`, the object key is the root followed by the descriptor digest, 128 hexadecimal characters in all. Both forms must be accepted.

## Capability bits

The capability bits are a 32-bit field in the hello. Bit 0 is encryption and is always set. Bit 1 is compression. Bit 2 is reserved. Bit 3 is peer exchange. Bit 4 is reserved. Bit 5 is block maps. Both sides use the bits that both set. The coding and delay capabilities were removed, because nothing implemented them.

## Compression

When the compression capability is negotiated and a payload is at least 128 bytes long, the sender may compress it and set flag 1 in the frame header. The engine applies this only when an entropy estimate is below 650. The compressed form begins with the plain length as a 4-byte little-endian integer. Each following mark is read in turn. A mark below 128 introduces a literal run of mark plus one bytes, copied as they are. A mark of 128 or more is a copy of (mark minus 125) bytes, which is between 3 and 130 bytes, taken from the output already produced. The copy distance is a 2-byte little-endian integer counted back from the current end of the output, and the copy is made one byte at a time, so a copy may overlap its own output. The decoder rejects a stream whose output length differs from the plain length. This rule is the `unpack` function in `vectors.py`, and the engine's codec is in `packages/core/native/pudn_accel/src/compression/lz_codec.c`, lines 207 to 297.

## Relay

A relay accepts the magic `PRL2`. A join message is 37 bytes long: the magic `PRL2`, a role byte, and a 32-byte meeting id. The roles are `C` for control, `G` for get, and `A` for answer. The meeting id is the SHA-256 digest of `PUDN-RELAY-V1|` followed by the root in lowercase hexadecimal. A control join is answered with the single byte `O` when it is accepted. A seeder opens a control connection with the role `C` and the id zeros. On that connection, each upstream message is one of `+` followed by an id to register, `-` followed by an id to remove, or `P` followed by zeros as a keep-alive. A downstream message from the relay is `D`, the id, and a 16-byte ticket, which tells the seeder to dial back.

A downloader sends a `G` join with the id. The relay answers with the single byte `O` once the join is matched to a holder, or with `N` when nobody holds the id. The seeder then dials back with an `A` join that carries the 16-byte ticket followed by 16 zero bytes, and the relay answers it with the single byte `O`. After `O`, the bytes on the connection belong to the peer session. The relay carries those bytes and cannot read them without the link. A relay also accepts a WebSocket connection, as described in RFC 6455 without extensions, on the same port, and carries the same bytes in it. The relay code is in `packages/sdk/native/pudn_sdk/src/relay.c`. Its limits are 512 connections, 32 per host, 512 identifiers, a join timeout of 5 seconds, a pairing idle timeout of 60 seconds, and a splice buffer of 65536 bytes. The limit of 32 connections per host does not apply to this machine. Native programs reach a relay that is named by a host name on port 443 through TLS 1.2 or newer, carrying a WebSocket. The messages inside are the same. The rates and connection limits that an operator sets are local choices and are not sent on the wire.

## Directory

Every directory packet begins with the magic `PDR1`, a kind byte, an 8-byte transaction, and the 32-byte id of the sender. That header is 45 bytes. The kinds are `F` for Find, `R` for Reply, and `A` for Announce. The description at the head of `directory.c` gives this layout, and `meeting` in `vectors.py` builds the examples. The key of a meeting is the SHA-256 digest of `PUDN-DIRECTORY-V1|` followed by the meeting id in hexadecimal.

A Find packet is the header, a 32-byte key, and zero bytes up to 800 bytes in total. The padding makes a reply never larger than its question.

A Reply packet is the header, the address the requester was seen at, an 8-byte token, a count and the records, and a count and the nodes. The address is 18 bytes: 16 bytes of IP address, in the IPv4-mapped form for IPv4, followed by a 2-byte port. The records follow after one byte with the number of records, at most 16. Each record is a kind byte, 0 for a peer and 1 for a relay, followed by an 18-byte address. The nodes follow after one byte with the number of nodes, at most 8. Each node is a 32-byte id followed by an 18-byte address. A record whose IP address is all zero means the answering node itself, at the given port. An empty reply has two zero counts and is 73 bytes long, as the vector `emptyReply` shows.

An Announce packet is the header, the 32-byte key, the 8-byte token, a kind byte, and a 2-byte port. It is 88 bytes long, as the vector `announce` shows. A record always holds the address the announcement came from, so no node can list another node's address.

The token is the first 8 bytes of the SHA-256 digest of the node's 32-byte secret, the 16-byte address, and an 8-byte little-endian period. The period is the current time divided by five minutes. A token is accepted when it matches the current period or the previous one. The directory keeps at most 8192 records, 64 per key, and 512 per host. A record expires after 30 minutes and is renewed every 10 minutes. The code is in `packages/sdk/native/pudn_sdk/src/directory.c`, lines 535 to 650, and the token check is in the function `token_is_good`.

## Local network announcement

The announcement is sent over UDP to the multicast group 239.255.77.77, port 47777. It is a datagram that begins with `PUDN2`, followed by a tag, the peer port, and the HTTP port, separated by spaces. The tag is the SHA-256 digest of `PUDN-LAN-V1|` followed by the object id, written in lowercase hexadecimal. The tag hides the id from anyone without the link, and it is the same on every announcement. The code is in `packages/player/native/pudn_player/src/lan_discovery.c`.

## Request window

A downloader starts with 4 open requests per peer, or as many as make 256 KiB, whichever is more. It then keeps twice what the line carries in the shortest measured answer time, and never more than 256 requests or 32 MiB. This is a choice of each implementation and is not visible on the wire. Neighbouring blocks from a web server are requested together, up to 4 MiB. The greeting's MAP, REG and PEX requests need not be awaited one by one: they may be sent together with the first block requests, and the answers come in the order of the questions.

## Signed text

A signature covers a text, not the binary descriptor. The text begins with the domain `PUDN-SIG-V1`, followed by the profile `portable-v1`, the name, the total size, the block size, the root, the file count, one entry per file, and the publisher key. Every field that holds text is written as its length in bytes, a colon, and the text itself, so that no two descriptors can share a signed text. The text is built by `signed_text` in `vectors.py`, and by `signed_message` in `packages/player/native/pudn_player/src/descriptor.c`, lines 140 to 157. The text has the following shape, where each field is separated by a vertical bar and each file entry by a semicolon.

```text
PUDN-SIG-V1|portable-v1|name=<len>:<name>|size=<total>|block=<block size>|root=<root hex>|files=<count>;<offset>,<length>,<len>:<path>,<len>:<kind>,<len>:<mime>,<len>:<container>|pub=<publisher key hex>
```

The example in `vectors.json` names an object `Ñandú` with the length prefix 7, which is the length in bytes of its UTF-8 form. Its signed text is:

```text
PUDN-SIG-V1|portable-v1|name=7:Ñandú|size=8|block=4|root=abcfa537c42b19fc46e0ff2d008e34ccf91bddecce43211badb5300bc2307874|files=3;0,5,9:a/one.txt,8:document,25:text/plain; charset=utf-8,4:text;5,0,9:a/two.txt,8:document,25:text/plain; charset=utf-8,4:text;5,3,9:três.bin,6:binary,24:application/octet-stream,6:binary|pub=03a107bff3ce10be1d70dd18e74bc09967e4d6309ba50d5f1ddc8664125531b8
```

## Sending

A send joins a giver and a taker at one meeting place. The place is the PBKDF2 result of the code with HMAC-SHA256, 600000 rounds, and the salt `PUDN-DROP-V1`. A code has 12 or 26 symbols from the alphabet `0123456789ABCDEFGHJKMNPQRSTVWXYZ`, which omits I, L, O and U. The last symbol is a check symbol: the sum, taken modulo 32, of the value of each earlier symbol times 2i+1, where i is its position, indexes the alphabet. A reader skips spaces, hyphens, and tabs, accepts lower case, reads the letter O as the digit 0, and reads the letters I and L as the digit 1 (`invite.c`). It refuses a wrong symbol, a wrong check symbol, a wrong length, and an empty text.

A link has the form `pudn://drop/v1/CODE`, optionally followed by the parameters `name`, `relay`, `peer`, and `circle`. The parameter `circle=1` marks a link that leads to a circle. A link may also appear after the fragment of a web address.

The caller sends a greeting `{"say":"hello","way":W,"commit":H}`, where W is `give`, `take`, or `meet`; the way `meet` is answered only by a circle, and where H is the SHA-256 digest of the text `PUDN-DROP-COMMIT-V1|` followed by the caller's number. The host answers `{"say":"welcome","number":N}` with its own number. The caller then shows its number, and the host accepts it only when the SHA-256 digest of the label and that number equals H.

Both ends then compute six check digits. The text hashed is `PUDN-DROP-CHECK-V1|K1|K2|caller|host`, where K1 is the line key from client to server, K2 the line key from server to client, and caller and host are the two numbers in hexadecimal. The first eight hexadecimal digits of the digest, read as an integer and reduced modulo 1000000, are printed with six digits and leading zeros. The pair secret of a contact is derived in the same way with the label `PUDN-DROP-PAIR-V1`.

The giver sends `{"say":"offer","remember":B,"items":[...]}`, where each item carries a name, a size, a number of files, and a seal. The seal is the SHA-256 digest of `PUDN-DROP-SEAL-V1|root|meta`, which binds the item to its root and metadata. The taker answers `yes`, `no`, `refused`, or `wait`. After a yes the giver sends `{"say":"links","links":[...]}`. The taker reports `moving` with the bytes received while it fetches, and `done` at the end.

The sending group of `packages/conformance/vectors.json`, generated by the function `sending` in `vectors.py`, fixes the codes, the accepted and refused spellings, the meeting places, the commitment, the check digits, the pair secret, and the seal. The engine is tested against that group for codes and places, and the JavaScript package for all of them.

## Circles

A circle is a set of devices that see each other wherever they are. One device keeps the circle and creates an invitation with a code of the long form, and the others join by that code or by a link with `circle=1`. The identifier of a device is the first 16 hexadecimal digits of the SHA-256 digest of `PUDN-DEVICE-V1|` followed by the code of the device's own address, and the keeper refuses an identifier that another line already holds, and its own.

A member announces itself with `{"say":"here","self":{"device":kind,"name":name,"address":link}}`. The keeper answers after each change with `{"say":"circle","devices":[...]}`, which lists every other device with its address. Both ends say `here` every five seconds, and a line silent for 20 seconds is taken as gone. A circle holds at most 32 devices, the keeper included. The kinds shown are phone, tablet, laptop, computer, and server; any other kind is shown as device. The message `circle` may carry an optional whole number `unreachable`, at most 32, and an absent field means 0. It is the number of other devices in the circle that are present and not listed in `devices`. For a member that the keeper can reach, these are the members with which the keeper shares no relay, and the keeper gives no addresses to them. For a member that the keeper cannot reach, `devices` is empty and the number counts every other device, the keeper included. The member adds the number to those it cannot reach itself. A malformed address still ends the line. The JavaScript keeper sends the number; the native engine reads it and does not send it.

The address of a device is an invitation to an inbox that lasts for one visit. What is sent goes from device to device, encrypted end to end, and never passes through the keeper. A relay may carry the encrypted bytes. The person receiving is asked before anything is taken, unless a limit or the flag `--yes` allows it. A relay named by another device is used only where that is allowed.

Trust. Encryption end to end protects what is sent against the relay and against anybody outside the circle. It does not protect against the members. The keeper hands out the addresses, and every member learns them, so the devices of a circle must trust each other. A dishonest keeper or member could wait in the place of another device. Only comparing the six check digits on the two screens reveals it. An implementation therefore shows the six digits on both screens and asks the person before anything is taken. A circle is for one's own devices and for people one trusts; for strangers, a single code is the right tool.

## Channels

A channel is a link that stays while what it leads to changes. The name of a channel is an Ed25519 public key, written as 64 lower case hexadecimal digits in the link `pudn://channel/v1/<key>`, with the optional parameters `at`, `name`, `relay`, and `peer`. A reader ignores parameters it does not know. The parameter `at` is the newest number known to the publisher when the link was made, and a follower refuses any notice with a lower number.

Peers meet at the place SHA-256 of the text `PUDN-CHANNEL-V1|` followed by the key in hexadecimal. The message `NOTE` (kind 10) carries a mark of 16 bytes, which is random for each place and by which a session recognises itself. After the mark comes a notice or nothing. The side that calls shows its best notice, and the other side answers with its own best notice. A notice that does not verify ends the connection.

A notice has the following layout, with the highest byte first: kind (1 byte), key (32), number (8), issued (8), expires (8), root (32), meta (32), bytes (8), files (4), object name (1 byte of length, then at most 255 bytes), channel name (1 byte of length, then at most 64 bytes), and a signature of 64 bytes. The signature covers the text `PUDN-NOTICE-V1|` followed by every byte before the signature. Numbers go up to 2^53-1, and text is UTF-8 without a zero byte. A signature whose S is not below the order of the group is refused, so that the same words have one signature only.

There are three kinds of notice. Kind 1 names and describes an object; it must expire, and its lifetime may be at most 366 days from the time it was issued. Kind 2 names an object that the owner took back and nothing else. Kind 3 ends the channel and names no object. When two notices are compared, an ended notice is the greatest, then the higher number wins, and then the greater bytes. Two different signed notices with the same number set the state `conflict`.

A channel is in one of the states empty, preparing, seeking, current, stale, withdrawn, or ended. A current notice becomes stale once its expiry has passed. The owner's word lasts 30 days unless told otherwise, and never less than 60 seconds, and the owner signs it again at half its life. A session checks with another holder at random intervals of 45 to 90 seconds. After it hears something new, it passes the news to the next holder within 5 seconds, so that the news spreads from each holder that has it. Any follower passes a notice on, and therefore the owner may be away.

## Security considerations

Content is accepted only when its blocks check against the root of the link, so a forged block is refused whoever serves it. The handshake proves that both sides hold the link, and it does not prove who either side is. Anyone who holds the link can download the object. An observer on the network sees addresses, times and sizes, but not the content of a protected session. The cryptographic code has not had an outside review.

Channels. The owner of a channel can withdraw what it names or end it. The session of the owner stops serving the object that the channel brought into it before the call returns, and the session of a follower does so once it hears of the notice. Files stay on disk. A channel does not delete copies that others have made, a program that ignores these rules may go on sharing, and a follower that is offline does not learn of a withdrawal until it returns. The plain link of an object is not revoked by itself. Losing the key means that nobody can publish or end the channel, and a stolen key can be ended for good by its owner. The key is kept in `channels.json` with mode 0600 in the state folder and is never shown in listings.
