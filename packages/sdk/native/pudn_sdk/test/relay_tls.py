#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
"""A relay that answers TLS on its own port: good clients, bad ones, and a renewed certificate. Linux only.

  relay_tls.py <pudn command> [javascript package folder]
"""
import os
import random
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import warnings

JOIN = b"PRL2G" + bytes(32)
WANTED = bytes(range(32))
UPGRADE = (b"GET / HTTP/1.1\r\nHost: localhost\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
           b"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n")
EXCHANGE = """
import { randomBytes } from 'node:crypto';
import { createDescriptor } from '%(js)s/src/format/index.js';
import { openLink, shareObject } from '%(js)s/src/peer/index.js';
const bytes = randomBytes(6_000_000);
const relays = ['wss://localhost:%(port)d/'];
const created = await createDescriptor([{ path: 'film.bin', blob: new Blob([bytes]) }]);
const shared = await shareObject(created, { relays });
const began = performance.now();
const remote = await openLink(shared.link, { relays });
const got = Buffer.from(await remote.files[0].arrayBuffer());
if (!got.equals(bytes)) throw new Error('other bytes arrived');
console.log(`${Math.round(performance.now() - began)} ms`);
process.exit(0);
"""


def check(what, held):
    print(f"  [{'OK' if held else 'FAILED'}] {what}", flush=True)
    if not held:
        sys.exit(1)


def make_certificate(folder, name):
    new = [os.path.join(folder, part) for part in ("key.new", "certificate.new")]
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", f"/CN={name}", "-addext", "subjectAltName=DNS:localhost",
                    "-keyout", new[0], "-out", new[1]], check=True, capture_output=True)
    for path in new:
        os.replace(path, path.removesuffix(".new") + ".pem")


def trusting(folder):
    return ssl.create_default_context(cafile=os.path.join(folder, "certificate.pem"))


def wrapped(port, folder):
    return trusting(folder).wrap_socket(socket.create_connection(("127.0.0.1", port), timeout=15), server_hostname="localhost")


def answer(connection, count):
    got = b""
    while len(got) < count:
        piece = connection.recv(count - len(got))
        if not piece:
            break
        got += piece
    return got


def masked(data):
    return bytes([0x82, 0x80 | len(data), 1, 2, 3, 4]) + bytes(byte ^ (1 + (i & 3)) for i, byte in enumerate(data))


def joins(port, folder):
    with wrapped(port, folder) as connection:
        connection.sendall(JOIN)
        return answer(connection, 1) == b"N"


def processor_seconds(pid):
    with open(f"/proc/{pid}/stat", encoding="utf-8") as file:
        fields = file.read().rsplit(")", 1)[1].split()
    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")


def leave_unread(port, folder, sharer, size):
    """A downloader inside TLS with a small window that reads nothing, and a sharer that sends and hangs up."""
    plain = socket.socket()
    plain.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    plain.settimeout(5)
    plain.connect(("127.0.0.1", port))
    asking = trusting(folder).wrap_socket(plain, server_hostname="localhost")
    asking.sendall(b"PRL2G" + WANTED)
    ticket = answer(sharer, 49)[33:]
    with socket.create_connection(("127.0.0.1", port), timeout=5) as sending:
        sending.sendall(b"PRL2A" + ticket + bytes(16))
        answer(sending, 1)
        sending.sendall(bytes(size))
    return asking


def main():
    warnings.simplefilter("ignore", DeprecationWarning)
    command = os.path.abspath(sys.argv[1])
    folder = tempfile.mkdtemp(prefix="pudn-tls-")
    make_certificate(folder, "first")
    files = ["--certificate", f"{folder}/certificate.pem", "--key", f"{folder}/key.pem"]
    refused = subprocess.run([command, "relay", "--port", "0", "--no-discovery", *files[:3], f"{folder}/none.pem"], capture_output=True, timeout=10)
    check("a relay does not start with a certificate it cannot use", refused.returncode != 0)
    relay = subprocess.Popen([command, "relay", "--port", "0", "--no-discovery", *files], stdout=subprocess.PIPE, text=True)
    try:
        port = int(relay.stdout.readline().split("port ")[1].split(",")[0])
        check("a peer joins inside TLS", joins(port, folder))
        with socket.create_connection(("127.0.0.1", port), timeout=15) as plain:
            plain.sendall(JOIN)
            check("a peer still joins without TLS", answer(plain, 1) == b"N")
        with wrapped(port, folder) as page:
            check("the connection is TLS 1.3", page.version() == "TLSv1.3")
            page.sendall(UPGRADE)
            head = b""
            while not head.endswith(b"\r\n\r\n"):
                head += page.recv(1)
            page.sendall(masked(JOIN))
            check("a page joins over a secure WebSocket", head.startswith(b"HTTP/1.1 101") and answer(page, 3) == b"\x82\x01N")
        old = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        old.check_hostname, old.verify_mode = False, ssl.CERT_NONE
        old.set_ciphers("ALL:@SECLEVEL=0")
        old.minimum_version, old.maximum_version = ssl.TLSVersion.TLSv1, ssl.TLSVersion.TLSv1_1
        try:
            old.wrap_socket(socket.create_connection(("127.0.0.1", port), timeout=15)).close()
            check("versions before TLS 1.2 are refused", False)
        except (ssl.SSLError, ConnectionError):
            check("versions before TLS 1.2 are refused", True)
        chance = random.Random(7)
        for _ in range(300):
            with socket.create_connection(("127.0.0.1", port), timeout=15) as bad:
                bad.sendall(b"\x16\x03" + chance.randbytes(chance.randrange(2, 400)))
        for _ in range(50):
            with wrapped(port, folder) as bad:
                bad.sendall(chance.randbytes(chance.randrange(4, 400)))
        idle = [socket.create_connection(("127.0.0.1", port)) for _ in range(40)]
        for one in idle:
            one.sendall(b"\x16\x03\x01\x02")
        check("it answers after broken greetings, and beside forty unfinished ones", relay.poll() is None and joins(port, folder))
        for one in idle:
            one.close()
        sharer = wrapped(port, folder)
        sharer.sendall(b"PRL2C" + bytes(32))
        check("a sharer registers inside TLS", answer(sharer, 1) == b"O")
        sharer.sendall(b"+" + WANTED)
        make_certificate(folder, "second")
        end = time.monotonic() + 15
        renewed = False
        while not renewed and time.monotonic() < end:
            time.sleep(0.5)
            try:
                renewed = joins(port, folder)
            except ssl.SSLError:
                pass
        with wrapped(port, folder) as asking:
            asking.sendall(b"PRL2G" + WANTED)
            called = answer(sharer, 49)
        check("a renewed certificate is shown without a restart, and open connections stay", renewed and called[:33] == b"D" + WANTED)
        sizes = [200000 * n for n in range(1, 25)]  # Past what the system itself holds for a client
        stuck = [leave_unread(port, folder, sharer, size) for size in sizes]
        time.sleep(0.5)
        before = processor_seconds(relay.pid)
        time.sleep(1)
        used = processor_seconds(relay.pid) - before
        check(f"clients that read nothing after the sharer left cost no processor time ({used:.2f} s of 1)", used < 0.3)
        for asking in stuck:
            asking.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
        whole = [len(answer(asking, size + 2)) == size + 1 for asking, size in zip(stuck, sizes)]
        check("and still get everything once they read", all(whole))
        for asking in stuck:
            asking.close()
        sharer.close()
        with open(f"{folder}/certificate.pem", "w", encoding="utf-8") as half:
            half.write("-----BEGIN CERTIFICATE-----\nhalf")
        time.sleep(6)
        with ssl._create_unverified_context().wrap_socket(socket.create_connection(("127.0.0.1", port), timeout=15)) as page:
            page.sendall(JOIN)
            check("a half-written renewal leaves the old certificate in use", answer(page, 1) == b"N")
        if len(sys.argv) > 2:
            script = os.path.join(folder, "exchange.mjs")
            with open(script, "w", encoding="utf-8") as file:
                file.write(EXCHANGE % {"js": os.path.abspath(sys.argv[2]), "port": port})
            done = subprocess.run(["node", script], capture_output=True, text=True, timeout=60, env={**os.environ, "NODE_TLS_REJECT_UNAUTHORIZED": "0"})
            if done.returncode != 0:
                print(done.stderr)
            check(f"two JavaScript clients exchange 6 MB over wss {done.stdout.strip()}", done.returncode == 0)
    finally:
        relay.terminate()
        check("the relay closes", relay.wait(20) == 0)
        shutil.rmtree(folder)


if __name__ == "__main__":
    main()
