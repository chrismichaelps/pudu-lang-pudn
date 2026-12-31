#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
"""A relay that answers TLS on its own port: good clients, bad ones, and a renewed certificate. Linux only.

  relay_tls.py <pudn command> [javascript package folder]
"""
import filecmp
import json
import os
import random
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import urllib.request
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


FETCH = """
import { readFileSync } from 'node:fs';
import { openLink } from '%(js)s/src/peer/computer.js';
const remote = await openLink('%(link)s');
const got = Buffer.from(await remote.files[0].arrayBuffer());
process.exit(got.equals(readFileSync('%(source)s')) ? 0 : 1);
"""


def check(what, held):
    print(f"  [{'OK' if held else 'FAILED'}] {what}", flush=True)
    if not held:
        sys.exit(1)


def make_certificate(folder, name, names="DNS:localhost"):
    new = [os.path.join(folder, part) for part in ("key.new", "certificate.new")]
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", f"/CN={name}", "-addext", f"subjectAltName={names}",
                    "-keyout", new[0], "-out", new[1]], check=True, capture_output=True)
    for path in new:
        os.replace(path, path.removesuffix(".new") + ".pem")


def modern(context):
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    return context


def trusting(folder):
    return modern(ssl.create_default_context(cafile=os.path.join(folder, "certificate.pem")))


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
    """A downloader inside TLS with a small window that reads nothing, and a sharer that sends and hangs up.

    Returns the downloader and the bytes that were sent, which is less than size where the system holds less.
    """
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
        sending.settimeout(0.2)
        sent = 0
        try:
            while sent < size:
                sent += sending.send(bytes(size - sent))
        except TimeoutError:
            pass  # The way is full, which is what this needs
    return asking, sent


def end_certificate(folder):
    """Sign the key in folder again, for a month that is long over."""
    settings = os.path.join(folder, "settings.cnf")
    with open(settings, "w", encoding="utf-8") as file:
        file.write(f"[ca]\ndefault_ca=own\n[own]\ndatabase={folder}/index\nnew_certs_dir={folder}\nrand_serial=yes\ndefault_md=sha256\n"
                   "policy=any\nx509_extensions=names\n[any]\ncommonName=supplied\n[names]\nsubjectAltName=DNS:localhost\nbasicConstraints=CA:TRUE\n"
                   "[req]\ndistinguished_name=who\n[who]\n")
    with open(os.path.join(folder, "index"), "w", encoding="utf-8"):
        pass
    key, request = os.path.join(folder, "key.pem"), os.path.join(folder, "request.pem")
    subprocess.run(["openssl", "req", "-new", "-config", settings, "-key", key, "-subj", "/CN=old", "-out", request], check=True, capture_output=True)
    subprocess.run(["openssl", "ca", "-batch", "-selfsign", "-notext", "-config", settings, "-keyfile", key, "-in", request, "-startdate", "20200101000000Z",
                    "-enddate", "20200201000000Z", "-out", os.path.join(folder, "certificate.pem")], check=True, capture_output=True)


class Relay:
    """A relay on the port that means TLS, and the count of sharers it sees."""

    def __init__(self, command, *options):
        self.process = subprocess.Popen([command, "relay", "--port", "443", "--no-discovery", "--status-port", "0", *options], stdout=subprocess.PIPE, text=True)
        started = self.process.stdout.readline()
        if not started:
            if shutil.which("ss"):
                subprocess.run(["ss", "-tanp", "sport = :443"], check=False)
            sys.exit("Port 443 is not free to use. Run as root, or lower net.ipv4.ip_unprivileged_port_start.")
        self.status_at = self.process.stdout.readline().split()[-1]

    def status(self):
        with urllib.request.urlopen(self.status_at, timeout=5) as reply:
            return json.load(reply)

    def sees_sharer(self, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if self.status()["sharers"] > 0:
                return True
            time.sleep(0.1)
        return False

    def close(self):
        self.process.terminate()
        self.process.wait(20)


class Node:
    """A native session that keeps to itself but for one relay."""

    def __init__(self, command, folder, trusted, relay="localhost:443"):
        self.command, self.home = command, tempfile.mkdtemp(dir=folder)
        self.environment = {**os.environ, "PUDN_HOME": self.home, "PUDN_DOWNLOADS": self.home + "/got", "PUDN_NO_DISCOVERY": "1"}
        if relay:
            self.environment["PUDN_RELAY"] = relay
        if trusted:
            self.environment["SSL_CERT_FILE"] = trusted
        self.process = subprocess.Popen([command, "daemon", "--port", "0", "--gateway-port", "0"], stdout=subprocess.PIPE, text=True, env=self.environment)
        self.process.stdout.readline()

    def run(self, *arguments):
        return subprocess.run([self.command, *arguments], check=True, capture_output=True, text=True, env=self.environment, timeout=60).stdout

    def close(self):
        self.process.terminate()
        self.process.wait(20)


def native_clients(command, folder, javascript):
    """Programs take the way pages take, and only to a relay that proves its name."""
    good = [os.path.join(folder, name) for name in ("certificate.pem", "key.pem")]
    make_certificate(folder, "native")
    source = os.path.join(folder, "film.bin")
    with open(source, "wb") as file:
        file.write(os.urandom(6_000_000))

    def refuses(what, certificate, trusted):
        relay = Relay(command, *(["--certificate", certificate[0], "--key", certificate[1]] if certificate else []))
        node = Node(command, folder, trusted)
        check(f"a program refuses {what}", not relay.sees_sharer(3))
        node.close()
        relay.close()

    other, old = os.path.join(folder, "other"), os.path.join(folder, "old")
    os.makedirs(other)
    os.makedirs(old)
    make_certificate(other, "other", names="DNS:elsewhere.example")
    make_certificate(old, "old")
    end_certificate(old)
    refuses("a certificate nobody vouches for", good, None)
    refuses("a certificate for another name", [f"{other}/certificate.pem", f"{other}/key.pem"], f"{other}/certificate.pem")
    refuses("a certificate that has ended", [f"{old}/certificate.pem", f"{old}/key.pem"], f"{old}/certificate.pem")
    refuses("a relay without TLS on this port", None, good[0])

    relay = Relay(command, "--certificate", good[0], "--key", good[1])
    seeder = Node(command, folder, good[0])
    check("a program registers at a relay over TLS", relay.sees_sharer(8))
    left = relay.status()["certificateSecondsLeft"]
    check(f"the relay tells how long its certificate lasts ({left} s)", 86400 < left <= 2 * 86400)
    link = seeder.run("share", source).split()[-1]
    link = "&".join(part for part in link.split("&") if not part.startswith("peer="))
    getter = Node(command, folder, good[0], relay=None)
    began = time.monotonic()
    getter.run("get", link, "--detach")
    got = os.path.join(getter.home, "got", "film.bin")
    while not os.path.exists(got) and time.monotonic() - began < 30:
        time.sleep(0.05)
    check(f"two programs exchange 6 MB through it ({time.monotonic() - began:.1f} s)", os.path.exists(got) and filecmp.cmp(source, got, shallow=False))
    if javascript:
        script = os.path.join(folder, "fetch.mjs")
        with open(script, "w", encoding="utf-8") as file:
            file.write(FETCH % {"js": javascript, "link": link, "source": source})
        done = subprocess.run(["node", script], capture_output=True, text=True, timeout=60, env={**os.environ, "NODE_EXTRA_CA_CERTS": good[0]})
        if done.returncode != 0:
            print(done.stderr)
        check("a JavaScript client gets it from the program through the same relay", done.returncode == 0)
    for one in (getter, seeder, relay):
        one.close()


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
                pass  # Still the old certificate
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
        for asking, _ in stuck:
            asking.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
        whole = [len(answer(asking, sent + 2)) == sent + 1 for asking, sent in stuck]
        check("and still get everything once they read", all(whole))
        for asking, _ in stuck:
            asking.close()
        sharer.close()
        with open(f"{folder}/certificate.pem", "w", encoding="utf-8") as half:
            half.write("-----BEGIN CERTIFICATE-----\nhalf")
        time.sleep(6)
        with modern(ssl._create_unverified_context()).wrap_socket(socket.create_connection(("127.0.0.1", port), timeout=15)) as page:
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
        closed = relay.wait(20) == 0
    check("the relay closes", closed)
    native_clients(command, folder, os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else None)
    shutil.rmtree(folder)


if __name__ == "__main__":
    main()
