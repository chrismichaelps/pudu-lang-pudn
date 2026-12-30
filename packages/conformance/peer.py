#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
"""Smallest useful PUDN peer, written from the specification: standard library only, no shared code.

get <link> <folder>                 download from the link's peers and verify
serve <file.pudn> <file> <port>     serve one single-file object
"""
import hashlib, hmac, json, os, socket, struct, sys, threading, urllib.parse

P = 2**255 - 19
HAVE, GETB, BLOCK, PEX, REG, BYE, DESC, MAP = range(1, 9)
CAPS = 1 << 0 | 1 << 3 | 1 << 5  # AEAD, PEX, MAP: no compression


def x25519(scalar, point):
    k = bytearray(scalar)
    k[0] &= 248; k[31] = k[31] & 127 | 64
    k = int.from_bytes(k, "little")
    x1 = int.from_bytes(point, "little") & (1 << 255) - 1
    x2, z2, x3, z3, swap = 1, 0, x1, 1, 0
    for t in range(254, -1, -1):
        bit = k >> t & 1
        if swap ^ bit: x2, x3, z2, z3 = x3, x2, z3, z2
        swap = bit
        a, b, c, d = x2 + z2, x2 - z2, x3 + z3, x3 - z3
        aa, bb, da, cb = a * a % P, b * b % P, d * a % P, c * b % P
        e = aa - bb
        x3, z3 = (da + cb) ** 2 % P, x1 * (da - cb) ** 2 % P
        x2, z2 = aa * bb % P, e * (aa + 121665 * e) % P
    if swap: x2, z2 = x3, z3
    return (x2 * pow(z2, P - 2, P) % P).to_bytes(32, "little")


def chacha_block(key, counter, nonce):
    s = list(struct.unpack("<4I", b"expand 32-byte k") + struct.unpack("<8I", key) + (counter,) + struct.unpack("<3I", nonce))
    w, m = s[:], 0xFFFFFFFF
    def q(a, b, c, d):
        w[a] = w[a] + w[b] & m; v = w[d] ^ w[a]; w[d] = (v << 16 | v >> 16) & m
        w[c] = w[c] + w[d] & m; v = w[b] ^ w[c]; w[b] = (v << 12 | v >> 20) & m
        w[a] = w[a] + w[b] & m; v = w[d] ^ w[a]; w[d] = (v << 8 | v >> 24) & m
        w[c] = w[c] + w[d] & m; v = w[b] ^ w[c]; w[b] = (v << 7 | v >> 25) & m
    for _ in range(10):
        q(0, 4, 8, 12); q(1, 5, 9, 13); q(2, 6, 10, 14); q(3, 7, 11, 15)
        q(0, 5, 10, 15); q(1, 6, 11, 12); q(2, 7, 8, 13); q(3, 4, 9, 14)
    return struct.pack("<16I", *(a + b & m for a, b in zip(w, s)))


def crypt(key, nonce, data):
    stream = b"".join(chacha_block(key, 1 + i, nonce) for i in range((len(data) + 63) // 64))[:len(data)]
    return (int.from_bytes(data, "big") ^ int.from_bytes(stream, "big")).to_bytes(len(data), "big")


def tag(key, nonce, aad, ct):
    otk = chacha_block(key, 0, nonce)[:32]
    r = int.from_bytes(otk[:16], "little") & 0x0FFFFFFC0FFFFFFC0FFFFFFC0FFFFFFF
    pad = lambda b: b + bytes(-len(b) % 16)
    acc = 0
    msg = pad(aad) + pad(ct) + struct.pack("<QQ", len(aad), len(ct))
    for i in range(0, len(msg), 16):
        acc = (acc + int.from_bytes(msg[i:i + 16] + b"\1", "little")) * r % (2**130 - 5)
    return (acc + int.from_bytes(otk[16:], "little") & 2**128 - 1).to_bytes(16, "little")


mac = lambda key, data: hmac.new(key, data, hashlib.sha256).digest()


class Conn:
    def __init__(self, sock, client, root):
        self.sock, self.sent, self.got = sock, 0, 0
        sock.settimeout(20)
        secret = os.urandom(32)
        link = hashlib.sha256(b"PUDN-LINK-V1|" + root.encode()).digest()
        mine = b"PSW2" + struct.pack(">I", CAPS) + x25519(secret, (9).to_bytes(32, "little"))
        if client:
            first = mine + mac(link, b"client.." + mine)
            sock.sendall(first)
            other = second = self.read(72)
            good = mac(link, b"server.." + first + second[:40])
        else:
            other = first = self.read(72)
            good = mac(link, b"client.." + first[:40])
        if other[:4] != b"PSW2" or not hmac.compare_digest(good, other[40:]): raise EOFError
        if not client:
            second = mine + mac(link, b"server.." + first + mine)
            sock.sendall(second)
        self.maps = struct.unpack(">I", other[4:8])[0] & CAPS & 32
        shared = x25519(secret, other[8:40])
        assert any(shared)
        prk = mac(mac(link, b"session." + first + second), shared)
        up, down = mac(prk, b"pudn-c2s-key\1"), mac(prk, b"pudn-s2c-key\1")
        self.tx, self.rx = (up, down) if client else (down, up)

    def read(self, n):
        out = b""
        while len(out) < n:
            part = self.sock.recv(n - len(out))
            if not part: raise EOFError
            out += part
        return out

    def send(self, kind, body=b""):
        aad = struct.pack(">BBI", kind, 0, len(body))
        nonce = bytes(4) + struct.pack("<Q", self.sent); self.sent += 1
        ct = crypt(self.tx, nonce, body)
        ct += tag(self.tx, nonce, aad, ct)
        self.sock.sendall(struct.pack(">I", len(ct)) + aad + ct)

    def recv(self):
        head = self.read(10)
        size, kind, flags, plain = struct.unpack(">IBBI", head)
        assert 16 <= size <= (4 << 20) + 64 and flags == 0 and plain == size - 16
        ct = self.read(size)
        nonce = bytes(4) + struct.pack("<Q", self.got); self.got += 1
        assert hmac.compare_digest(tag(self.rx, nonce, head[4:], ct[:-16]), ct[-16:])
        return kind, crypt(self.rx, nonce, ct[:-16])

    def ask(self, kind, body, answer=None):
        self.send(kind, body)
        got, data = self.recv()
        assert got == (answer or kind)
        return data


sha = lambda b: hashlib.sha256(b).hexdigest()


def merkle(leaves):
    level = [sha(b"\0PUDN-LEAF-V1|" + d.encode()) for d in leaves]
    while len(level) > 1:
        level = [sha(b"\1PUDN-NODE-V1|" + level[i].encode() + b"|" + level[i + 1].encode()) if i + 1 < len(level) else level[i]
                 for i in range(0, len(level), 2)]
    return level[0]


def get(link, folder):
    q = urllib.parse.parse_qs(urllib.parse.urlsplit(link).query)
    root, meta = q["root"][0], q["meta"][0]
    host, port = q["peer"][0].rsplit(":", 1)
    conn = Conn(socket.create_connection((host, int(port)), 10), True, root)
    conn.send(DESC, (root + (meta if conn.maps else "")).encode())
    raw, more = bytearray(), 1
    while more:
        kind, part = conn.recv()
        assert kind == DESC and part and len(raw) < 16 << 20
        more = part[0]
        raw += part[1:]
    assert sha(raw) == meta, "descriptor does not match the link"
    d = json.loads(raw)
    digests = [b["digestHex"] for b in d["blocks"]]
    assert merkle(digests) == root, "blocks do not add up to the root"
    if conn.maps:
        held = conn.ask(MAP, root.encode())
        assert all(held[i // 8] >> i % 8 & 1 for i in range(len(digests)))
    name = d["name"]
    assert "/" not in name and name not in (".", "..")
    with open(os.path.join(folder, name), "wb") as out:
        for digest in digests:
            block = conn.ask(GETB, digest.encode(), BLOCK)
            assert sha(block) == digest, "forged block"
            out.write(block)
    conn.send(BYE)
    print(f"verified {len(digests)} blocks of {name}")


def serve(descriptor, path, port):
    with open(descriptor, "rb") as f: raw = f.read()
    d = json.loads(raw)
    root, digests = d["merkleRoot"], {b["digestHex"]: b for b in d["blocks"]}
    with open(path, "rb") as f: data = f.read()
    bits = bytearray((len(d["blocks"]) + 7) // 8)
    for i in range(len(d["blocks"])): bits[i // 8] |= 1 << i % 8

    def answer(sock):
        try:
            conn = Conn(sock, False, root)
            while True:
                kind, body = conn.recv()
                text = body.decode()
                if kind == BYE: return
                if kind == DESC:
                    known = text[:64] == root
                    parts = [raw[i:i + 12288] for i in range(0, len(raw), 12288)] if known else []
                    for i, part in enumerate(parts): conn.send(DESC, bytes([i + 1 < len(parts)]) + part)
                    if not known: conn.send(DESC)
                elif kind == MAP: conn.send(MAP, bytes(bits) if text[:64] == root else b"")
                elif kind == HAVE: conn.send(HAVE, bytes([text in digests]))
                elif kind == REG: conn.send(REG, b"\1")
                elif kind == PEX: conn.send(PEX)
                elif kind == GETB:
                    b = digests.get(text)
                    conn.send(BLOCK, data[b["offset"]:b["offset"] + b["length"]] if b else b"")
        except (EOFError, OSError):
            pass  # The other side left, which ends the session
        finally:
            sock.close()

    server = socket.create_server(("127.0.0.1", port))
    print("serving", flush=True)
    while True: threading.Thread(target=answer, args=(server.accept()[0],), daemon=True).start()


if __name__ == "__main__":
    if sys.argv[1] == "get": get(*sys.argv[2:])
    else: serve(sys.argv[2], sys.argv[3], int(sys.argv[4]))
