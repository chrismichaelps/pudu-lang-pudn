#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
"""Work out every published test vector from the rules alone, using no PUDN library.

vectors.py            write vectors.json
vectors.py --check    fail when vectors.json is not what the rules give
"""
import hashlib, json, pathlib, struct, sys, urllib.parse
from peer import P, crypt, mac, merkle, sha, tag, x25519

HERE = pathlib.Path(__file__).parent
ID = "pudn:obj:v1:sha256-v1:"
BASE = (9).to_bytes(32, "little")

# Ed25519 as RFC 8032 describes it, on affine points: slow, short, and only for these few texts
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, P - 2, P) % P
GY = 4 * pow(5, P - 2, P) % P


def recover_x(y):
    xx = (y * y - 1) * pow(D * y * y + 1, P - 2, P)
    x = pow(xx, (P + 3) // 8, P)
    if (x * x - xx) % P: x = x * pow(2, (P - 1) // 4, P) % P
    return P - x if x & 1 else x


def add(a, b):
    t = D * a[0] * b[0] * a[1] * b[1]
    return ((a[0] * b[1] + b[0] * a[1]) * pow(1 + t, P - 2, P) % P, (a[1] * b[1] + a[0] * b[0]) * pow(1 - t, P - 2, P) % P)


def times(n, point=(recover_x(GY), GY)):
    out = (0, 1)
    while n:
        if n & 1: out = add(out, point)
        point, n = add(point, point), n >> 1
    return (out[1] | (out[0] & 1) << 255).to_bytes(32, "little")


def ed25519(seed, message):
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little") & (1 << 254) - 8 | 1 << 254
    number = lambda *parts: int.from_bytes(hashlib.sha512(b"".join(parts)).digest(), "little") % L
    public, r = times(a), number(h[32:], message)
    start = times(r)
    return public.hex(), (start + ((r + number(start, public, message) * a) % L).to_bytes(32, "little")).hex()


# Objects
field = lambda text: f"{len(text.encode())}:{text}"
MEDIA = {"txt": ("document", "text/plain; charset=utf-8", "text"), "bin": ("binary", "application/octet-stream", "binary")}


def signed_text(d, public):
    files = "".join(f";{f['offset']},{f['length']},{field(f['path'])},{field(f['kind'])},{field(f['mimeType'])},{field(f['container'])}"
                    for f in d["files"])
    return (f"PUDN-SIG-V1|portable-v1|name={field(d['name'])}|size={d['totalSize']}|block={d['blockSize']}"
            f"|root={d['merkleRoot']}|files={len(d['files'])}{files}|pub={public}")


def describe(name, files, size, seed=None):
    content = b"".join(data for _, data in files)
    blocks = [content[i:i + size] for i in range(0, len(content), size)] or [b""]
    root = merkle([sha(b) for b in blocks])
    entries, at = [], 0
    for i, (path, data) in enumerate(files):
        kind, mime, container = MEDIA[path.rsplit(".", 1)[1]]
        entries.append({"index": i, "path": path, "offset": at, "length": len(data), "kind": kind, "mimeType": mime, "container": container})
        at += len(data)
    d = {"formatVersion": 1, "protocolVersion": 1, "objectId": ID + root, "merkleRoot": root, "name": name, "totalSize": len(content),
         "blockSize": size, "blockCount": len(blocks), "files": entries}
    out = {"content": content.hex()}
    if seed:
        public = ed25519(seed, b"")[0]
        out["signedText"] = signed_text(d, public)
        d["publisherKeyHex"], d["signatureHex"] = ed25519(seed, out["signedText"].encode())
    d["blocks"] = [{"index": i, "offset": i * size, "length": len(b), "digestHex": sha(b)} for i, b in enumerate(blocks)]
    return {**out, "text": json.dumps(d, ensure_ascii=False, separators=(",", ":"))}


def descriptors():
    text = b"".join(b"line %03d\n" % i for i in range(8))
    good = {f"{n} blocks": describe("note.txt", [("note.txt", text[:16 * n])], 16) for n in (1, 2, 3, 4)}
    good["5 blocks, the last one short"] = describe("note.txt", [("note.txt", text[:70])], 16)
    good["nothing at all"] = describe("empty.txt", [("empty.txt", b"")], 16384)
    good["a folder, signed"] = describe("Ñandú", [("a/one.txt", b"first"), ("a/two.txt", b""), ("três.bin", b"\0\1\2")], 4, bytes(range(32)))
    base = json.loads(good["2 blocks"]["text"])
    signed = json.loads(good["a folder, signed"]["text"])

    def bad(source, change):
        d = json.loads(json.dumps(source))
        change(d)
        return json.dumps(d, ensure_ascii=False, separators=(",", ":"))

    put = lambda *path: lambda d, value=path[-1]: _set(d, path[:-1], value)
    return good, {
        "another root": bad(base, put("merkleRoot", "0" * 64)),
        "a block digest that does not add up": bad(base, put("blocks", 0, "digestHex", "0" * 64)),
        "a gap between blocks": bad(base, put("blocks", 1, "offset", 17)),
        "a size that is not the sum": bad(base, put("totalSize", 33)),
        "blocks out of order": bad(base, put("blocks", 1, "index", 0)),
        "no blocks": bad(base, put("blocks", [])),
        "an unknown format": bad(base, put("formatVersion", 2)),
        "a path out of the folder": bad(signed, put("files", 0, "path", "../one.txt")),
        "a path that is a folder of another": bad(signed, put("files", 1, "path", "a")),
        "the same path twice": bad(signed, put("files", 1, "path", "a/one.txt")),
        "files that do not cover the content": bad(signed, put("files", 2, "length", 2)),
        "a name with a slash": bad(base, put("name", "a/b.txt")),
        "a signature over another name": bad(signed, put("name", "other")),
        "a signature over another type": bad(signed, put("files", 0, "mimeType", "text/html")),
        "a key without a signature": bad(signed, lambda d: d.pop("signatureHex")),
        "a member twice": good["1 blocks"]["text"].replace('"name":', '"name":"x","name":', 1),
        "text after the end": good["1 blocks"]["text"] + "{}",
    }


def _set(d, path, value):
    for step in path[:-1]: d = d[step]
    d[path[-1]] = value


# Links
def links():
    root, meta = "ab" * 32, "cd" * 32
    start = f"pudn://v1/{ID}{root}"
    parsed = lambda **more: {"root": root, "meta": "", "name": "", "peers": [], "relays": [], "sources": [], **more}
    folder = "https://files.example/a%20b/"
    full = (f"{start}?root={root}&meta={meta}&name=%C3%91and%C3%BA%20%26%20co&peer=192.0.2.7:47700&peer=[2001:db8::7]:47700"
            f"&relay=relay.example:443&web={urllib.parse.quote(folder, safe='')}")
    good = {
        "only the root": {"text": f"{start}?root={root}", "parsed": parsed(), "exact": True},
        "every parameter": {"text": full, "exact": True, "parsed": parsed(
            meta=meta, name="Ñandú & co", peers=["192.0.2.7:47700", "[2001:db8::7]:47700"], relays=["relay.example:443"], sources=[folder])},
        "unknown parameters are ignored": {"text": f"{start}?new=1&root={root}&later", "parsed": parsed(), "exact": False},
        "bad hints are ignored": {"text": f"{start}?root={root}&peer=nowhere&peer=192.0.2.7:0&relay=x&name=a%2Fb&web=ftp%3A%2F%2Fx%2F&web=https%3A%2F%2Fu%40x%2F",
                                  "parsed": parsed(), "exact": False},
        "at most eight peers": {"text": f"{start}?root={root}" + "".join(f"&peer=192.0.2.{i}:1" for i in range(1, 11)),
                                "parsed": parsed(peers=[f"192.0.2.{i}:1" for i in range(1, 9)]), "exact": False},
    }
    return good, {
        "another scheme": f"http://v1/{ID}{root}?root={root}", "another version": f"pudn://v2/{ID}{root}?root={root}",
        "no root": f"{start}?meta={meta}", "a root that disagrees": f"{start}?root={meta}", "a root twice": f"{start}?root={root}&root={root}",
        "a digest in capitals": f"{start}?root={root}&meta={meta.upper()}", "a digest twice": f"{start}?root={root}&meta={meta}&meta={meta}",
        "a short digest": f"{start}?root={root}&meta=cd", "no parameters": start,
    }


# Sessions
def frame(key, count, kind, body, flags=0, plain=None):
    aad = struct.pack(">BBI", kind, flags, len(body) if plain is None else plain)
    nonce = bytes(4) + struct.pack("<Q", count)
    sealed = crypt(key, nonce, body)
    sealed += tag(key, nonce, aad, sealed)
    return struct.pack(">I", len(sealed)) + aad + sealed


def unpack(data):
    """Compressed form: plain length, then literal runs (up to 0x7f) and copies of 3 or more earlier bytes."""
    size, at, out = struct.unpack("<I", data[:4])[0], 4, b""
    while at < len(data):
        mark, at = data[at], at + 1
        if mark < 128:
            out, at = out + data[at:at + mark + 1], at + mark + 1
        else:
            back, at = struct.unpack("<H", data[at:at + 2])[0], at + 2
            for _ in range(mark - 125): out += out[-back:][:1]
    assert len(out) == size
    return out


def handshake():
    root = "ab" * 32
    client_secret, server_secret = bytes(range(1, 33)), bytes(range(33, 65))
    link = hashlib.sha256(b"PUDN-LINK-V1|" + root.encode()).digest()
    opening = lambda secret: b"PSW2" + struct.pack(">I", 0b101001) + x25519(secret, BASE)
    client = opening(client_secret)
    client += mac(link, b"client.." + client)
    server = opening(server_secret)
    server += mac(link, b"server.." + client + server)
    shared = x25519(client_secret, server[8:40])
    prk = mac(mac(link, b"session." + client + server), shared)
    up, down = mac(prk, b"pudn-c2s-key\1"), mac(prk, b"pudn-s2c-key\1")
    small = b"\x05\0\0\0" + b"\x04hello"
    packed = struct.pack("<I", 200) + b"\x03pudn" + b"\xff\x04\0" + b"\xbf\x04\0"
    assert unpack(small) == b"hello" and unpack(packed) == b"pudn" * 50
    frames = [(up, "client", 0, 7, (root + "cd" * 32).encode()), (up, "client", 1, 2, b"0" * 64), (up, "client", 2**32 + 1, 6, b""),
              (down, "server", 0, 3, bytes(range(200)))]
    return {
        "root": root, "clientSecret": client_secret.hex(), "serverSecret": server_secret.hex(), "clientHello": client.hex(),
        "serverHello": server.hex(), "shared": shared.hex(), "clientToServerKey": up.hex(), "serverToClientKey": down.hex(),
        "frames": [{"from": who, "count": n, "kind": kind, "body": body.hex(), "frame": frame(key, n, kind, body).hex()}
                   for key, who, n, kind, body in frames],
        "compressedFrames": [
            {"from": "server", "count": 1, "kind": 3, "body": b"hello".hex(), "frame": frame(down, 1, 3, small, 1, 5).hex()},
            {"from": "server", "count": 2, "kind": 3, "body": (b"pudn" * 50).hex(), "frame": frame(down, 2, 3, packed, 1, 200).hex()}],
    }


def meeting():
    root = "ab" * 32
    meet = hashlib.sha256(f"PUDN-RELAY-V1|{root}".encode())
    ticket = bytes(range(16))
    key = hashlib.sha256(f"PUDN-DIRECTORY-V1|{meet.hexdigest()}".encode())
    head = lambda kind: b"PDR1" + kind + bytes(range(8)) + b"\x11" * 32
    seen = bytes(10) + b"\xff\xff" + bytes([192, 0, 2, 7]) + struct.pack(">H", 47700)
    return {
        "root": root, "meetingId": meet.hexdigest(),
        "relay": {"offer": (b"PRL2C" + bytes(32)).hex(), "add": (b"+" + meet.digest()).hex(), "remove": (b"-" + meet.digest()).hex(),
                  "keepAlive": (b"P" + bytes(32)).hex(), "get": (b"PRL2G" + meet.digest()).hex(),
                  "call": (b"D" + meet.digest() + ticket).hex(), "answer": (b"PRL2A" + ticket + bytes(16)).hex()},
        "directory": {"key": key.hexdigest(), "find": (head(b"F") + key.digest()).ljust(800, b"\0").hex(),
                      "announce": (head(b"A") + key.digest() + b"\x22" * 8 + b"\1" + struct.pack(">H", 47790)).hex(),
                      "emptyReply": (head(b"R") + seen + b"\x22" * 8 + b"\0\0").hex()},
        "lan": f"PUDN2 {hashlib.sha256(f'PUDN-LAN-V1|{ID}{root}'.encode()).hexdigest()} 47700 47780",
    }


SYMBOLS = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"


def code_of(symbols):
    return symbols + SYMBOLS[sum((2 * i + 1) * SYMBOLS.index(c) for i, c in enumerate(symbols)) % 32]


def sending():
    digest = lambda *parts: hashlib.sha256("|".join(parts).encode()).hexdigest()
    place = lambda code: hashlib.pbkdf2_hmac("sha256", code.encode(), b"PUDN-DROP-V1", 600000).hex()
    short, long = code_of("7K2M9QX4TB0"), code_of("0123456789ABCDEFGHJKMNPQR")
    wrong = short[:-1] + SYMBOLS[(SYMBOLS.index(short[-1]) + 1) % 32]
    up, down, caller, host = "11" * 32, "22" * 32, "33" * 32, "44" * 32
    ends = (up, down, caller, host)
    root, meta = "ab" * 32, "cd" * 32
    return {
        "codes": {
            "a short one": {"text": short, "code": short, "place": place(short)},
            "a long one": {"text": long, "code": long, "place": place(long)},
            "as people write it": {"text": f" {short[:4].lower()}-{short[4:8]} {short[8:]}".replace("0", "o"), "code": short, "place": place(short)},
            "in a link": {"text": f"pudn://drop/v1/{short}?name=Ana%20B&relay=192.0.2.7:47790&peer=192.0.2.8:47700", "code": short, "place": place(short),
                          "name": "Ana B", "relays": ["192.0.2.7:47790"], "peers": ["192.0.2.8:47700"]},
            "behind a web address": {"text": f"https://example.org/get#drop/v1/{short}?later=1", "code": short, "place": place(short)},
            "to a circle": {"text": f"pudn://drop/v1/{long}?relay=192.0.2.7:47790&circle=1", "code": long, "place": place(long),
                            "relays": ["192.0.2.7:47790"], "circle": True},
            "to no circle": {"text": f"pudn://drop/v1/{long}?circle=yes", "code": long, "place": place(long)}},
        "devices": [{"code": code, "id": digest("PUDN-DEVICE-V1", code)[:16]} for code in (long, code_of("ZYXWVTSRQPNMKJHGFEDCBA987"))],
        "badCodes": {"empty": "", "a wrong symbol": wrong, "one too few": short[1:], "two swapped": short[1] + short[0] + short[2:],
                     "a letter outside the alphabet": "U" + short[1:], "a link without a code": "pudn://drop/v1/"},
        "talk": {
            "clientToServerKey": up, "serverToClientKey": down, "callerNumber": caller, "hostNumber": host,
            "commit": digest("PUDN-DROP-COMMIT-V1", caller), "check": f"{int(digest('PUDN-DROP-CHECK-V1', *ends)[:8], 16) % 1000000:06d}",
            "pairSecret": digest("PUDN-DROP-PAIR-V1", *ends), "root": root, "meta": meta, "seal": digest("PUDN-DROP-SEAL-V1", root, meta)},
    }


def notice(kind, seed, number, issued, expires=0, root="", meta="", size=0, files=0, title="", name="", change=None):
    words = lambda text: bytes([len(text.encode())]) + text.encode()
    body = (bytes([kind]) + bytes.fromhex(ed25519(seed, b"")[0]) + struct.pack(">QQQ", number, issued, expires) + bytes.fromhex(root or "00" * 32)
            + bytes.fromhex(meta or "00" * 32) + struct.pack(">QI", size, files) + words(title) + words(name))
    body = change(body) if change else body
    return body + bytes.fromhex(ed25519(seed, b"PUDN-NOTICE-V1|" + body)[1])


def channels():
    seed, other = bytes(range(32)), bytes(range(1, 33))
    key, root, meta = ed25519(seed, b"")[0], "ab" * 32, "cd" * 32
    now, month = 1800000000, 30 * 86400
    shown = dict(root=root, meta=meta, size=1234567, files=2, title="Caf\u00e9 film", name="Ana's news")
    current = notice(1, seed, 1800000000123, now, now + month, **shown)
    fields = lambda kind, number, **more: {"kind": kind, "key": key, "number": number, "issued": now, "expires": 0, "root": "", "meta": "", "bytes": 0,
                                           "files": 0, "title": "", "name": "", **more}
    good = {
        "current": {"bytes": current.hex(), "parsed": fields("current", 1800000000123, expires=now + month, root=root, meta=meta, bytes=1234567, files=2,
                                                              title=shown["title"], name=shown["name"])},
        "withdrawn": {"bytes": notice(2, seed, 1800000000124, now, root=root).hex(), "parsed": fields("withdrawn", 1800000000124, root=root)},
        "ended": {"bytes": notice(3, seed, 1, now, name="Gone").hex(), "parsed": fields("ended", 1, name="Gone")},
        "the largest number": {"bytes": notice(3, seed, 2**53 - 1, now).hex(), "parsed": fields("ended", 2**53 - 1)},
    }
    number = int.from_bytes(current[-32:], "little") + L
    make = lambda **changes: notice(**{**dict(kind=1, seed=seed, number=5, issued=now, expires=now + month, **shown), **changes}).hex()
    bad = {
        "a signature that was changed": (current[:-64] + bytes([current[-64] ^ 1]) + current[-63:]).hex(),
        "a second signature for the same words": (current[:-32] + number.to_bytes(32, "little")).hex(),
        "signed by another key": (current[:-64] + notice(1, other, 1800000000123, now, now + month, **shown)[-64:]).hex(),
        "a changed number": (current[:40] + bytes([current[40] ^ 1]) + current[41:]).hex(),
        "one byte too many": (current + b"\0").hex(), "one byte too few": current[:-1].hex(), "nothing": "",
        "a kind nobody knows": make(kind=4), "number 0": make(number=0), "a number that is too large": make(number=2**53),
        "current for ever": make(expires=0), "current for too long": make(expires=now + 366 * 86400 + 1), "over before it began": make(expires=now),
        "current without an object": make(root=""), "current without a name": make(title=""), "current without files": make(files=0),
        "withdrawn with an end": make(kind=2, meta="", size=0, files=0, title=""), "ended with an object": notice(3, seed, 5, now, root=root).hex(),
        "text that is no text": make(change=lambda body: body.replace("\u00e9".encode(), b"\xff\xfe")),
        "a zero inside of text": make(title="a\0b"), "a channel name that is too long": make(name="n" * 65),
    }
    lead = f"pudn://channel/v1/{key}"
    link = lambda text, **more: {"text": text, "key": key, "at": 0, "name": "", "relays": [], "peers": [], **more}
    return {
        "key": key, "place": hashlib.sha256(f"PUDN-CHANNEL-V1|{key}".encode()).hexdigest(), "notices": good, "badNotices": bad,
        # Each one takes the place of every one before it
        "order": [make(number=4), make(number=5), notice(2, seed, 5, now, root=root).hex(), make(number=6), notice(3, seed, 1, now).hex(),
                  notice(3, seed, 1, now, name="Gone").hex()],
        "links": {
            "only a key": link(lead), "with everything": link(f"{lead}?at=1800000000123&name=Ana%20B&relay=192.0.2.7:47790&peer=192.0.2.8:47700&later=1",
                                                               at=1800000000123, name="Ana B", relays=["192.0.2.7:47790"], peers=["192.0.2.8:47700"]),
            "behind a web address": link(f"https://example.org/read#channel/v1/{key}?at=7", at=7), "a number that is none": link(f"{lead}?at=7x")},
        "badLinks": {"empty": "", "a short key": lead[:-1], "a long key": lead + "0", "large letters": f"pudn://channel/v1/{'AB' * 32}",
                     "an object": f"pudn://v1/{ID}{root}?root={root}"},
    }


def every():
    good_links, bad_links = links()
    good_descriptors, bad_descriptors = descriptors()
    return {
        "version": 1, "links": good_links, "badLinks": bad_links, "descriptors": good_descriptors, "badDescriptors": bad_descriptors,
        "publisherSeed": bytes(range(32)).hex(), "session": handshake(), "meeting": meeting(), "sending": sending(), "channels": channels(),
    }


if __name__ == "__main__":
    # Published values that this arithmetic must reproduce first: RFC 7748, RFC 8032, RFC 8439
    scalar = bytes.fromhex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4")
    point = bytes.fromhex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")
    assert x25519(scalar, point).hex() == "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"
    seed = bytes.fromhex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60")
    assert ed25519(seed, b"")[0] == "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"
    otk, message = bytes(range(0x80, 0xA0)), b"Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it."
    nonce, aad = bytes.fromhex("070000004041424344454647"), bytes.fromhex("50515253c0c1c2c3c4c5c6c7")
    assert tag(otk, nonce, aad, crypt(otk, nonce, message)).hex() == "1ae10b594f09e26a7e902ecbd0600691"
    text = json.dumps(every(), ensure_ascii=False, indent=1) + "\n"
    path = HERE / "vectors.json"
    if "--check" in sys.argv:
        assert path.read_text("utf-8") == text, "vectors.json is not what the rules give"
        print("  [OK] the published vectors follow from the rules")
    else:
        path.write_text(text, "utf-8")
