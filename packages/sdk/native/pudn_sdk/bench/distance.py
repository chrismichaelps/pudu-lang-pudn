#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
"""Times downloads over long and lossy lines, beside plain HTTP on the same line.

Runs as root on Linux with iproute2. Every line is a pair of network namespaces
joined by a virtual cable whose delay, loss, and speed the kernel keeps.

  distance.py <pudn command> [--lines 0,50,150,300,1000,150:0.1] [--rounds 3] [--megabytes 16] [--megabits 100]

A line is its round trip in milliseconds, and after a colon its loss in percent.
"""
import argparse
import functools
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

SEED, WEB_PORT, PEER_PORT, RELAY_PORT = "10.9.0.1", 8000, 47700, 47790
SMALL_BYTES = 40_000
PARTS = 8
TIMEOUT = 240


class Files(BaseHTTPRequestHandler):
    """Plain HTTP with byte ranges."""
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        name = self.path.removeprefix("/")
        if name not in os.listdir("."):
            self.send_error(404)
            return
        with open(name, "rb") as file:
            size = os.fstat(file.fileno()).st_size
            asked = self.headers.get("range")
            first, last = 0, size - 1
            if asked:
                first, last = (int(x) for x in asked.removeprefix("bytes=").split("-"))
            self.send_response(206 if asked else 200)
            self.send_header("content-length", str(last - first + 1))
            self.end_headers()
            self.wfile.flush()
            self.connection.sendfile(file, first, last - first + 1)

    def log_message(self, *_):
        pass


def http_part(url, first=None, last=None):
    request = urllib.request.Request(url, headers={} if first is None else {"range": f"bytes={first}-{last}"})
    with urllib.request.urlopen(request, timeout=TIMEOUT) as reply:
        return sum(len(piece) for piece in iter(lambda: reply.read(1 << 18), b""))


def http_fetch(url, size, parts):
    """Runs inside the receiving namespace and prints the seconds taken."""
    start = time.monotonic()
    if parts == 1:
        got = http_part(url)
    else:
        step = -(-size // parts)
        with ThreadPoolExecutor(parts) as pool:
            got = sum(pool.map(lambda i: http_part(url, i * step, min(size, (i + 1) * step) - 1), range(parts)))
    assert got == size, f"{got} of {size} bytes"
    print(time.monotonic() - start)


class Line:
    def __init__(self, number, text, command, folder, megabits):
        delay, _, loss = text.partition(":")
        self.delay, self.loss = float(delay), float(loss or 0)
        self.command, self.folder = command, os.path.join(folder, f"line{number}")
        self.near, self.far = f"pudn-near{number}", f"pudn-far{number}"
        self.children = []
        os.makedirs(self.folder)
        for space in (self.near, self.far):
            run("ip", "netns", "add", space)
            run("ip", "-n", space, "link", "set", "lo", "up")
        run("ip", "link", "add", "cable", "netns", self.near, "type", "veth", "peer", "name", "cable", "netns", self.far)
        for space, address in ((self.near, SEED), (self.far, "10.9.0.2")):
            run("ip", "-n", space, "address", "add", address + "/24", "dev", "cable")
            run("ip", "-n", space, "link", "set", "cable", "up")
            shape = ["delay", f"{self.delay / 2}ms", "rate", f"{megabits}mbit", "limit", "20000"]
            if self.loss:
                shape += ["loss", f"{self.loss}%"]
            run("ip", "netns", "exec", space, "tc", "qdisc", "add", "dev", "cable", "root", "netem", *shape)

    def close(self):
        for child in self.children:
            child.terminate()
        for child in self.children:
            child.wait()
        for space in (self.near, self.far):
            run("ip", "netns", "delete", space)

    def start(self, space, *command, **environment):
        self.children.append(subprocess.Popen(["ip", "netns", "exec", space, *command], stdout=subprocess.DEVNULL, env={**os.environ, **environment}))

    def pudn(self, space, home, *arguments, **environment):
        return subprocess.run(["ip", "netns", "exec", space, self.command, *arguments], check=True, capture_output=True, text=True,
                              env={**os.environ, "PUDN_HOME": home, **environment}).stdout

    def share(self, source):
        """Serves the files over HTTP and PUDN and returns the link of each."""
        home = os.path.join(self.folder, "seed")
        self.start(self.near, sys.executable, os.path.abspath(__file__), "--serve", source)
        self.start(self.near, self.command, "relay", "--port", str(RELAY_PORT), "--no-discovery")
        time.sleep(1)
        self.start(self.near, self.command, "daemon", PUDN_HOME=home, PUDN_NO_DISCOVERY="1", PUDN_ADVERTISE=f"{SEED}:{PEER_PORT}", PUDN_RELAY=f"{SEED}:{RELAY_PORT}")
        time.sleep(1)
        links = {}
        for name in sorted(os.listdir(source)):
            links[name] = self.pudn(self.near, home, "share", os.path.join(source, name)).split()[-1]
        return links

    def http(self, name, size, parts):
        return float(subprocess.run(["ip", "netns", "exec", self.far, sys.executable, os.path.abspath(__file__), "--fetch", f"http://{SEED}:{WEB_PORT}/{name}", str(size), str(parts)],
                                    check=True, capture_output=True, text=True).stdout)

    def get(self, link, kept):
        """Seconds from handing a running session the link to holding every byte."""
        link = "&".join(part for part in link.split("&") if not part.startswith(("peer=", "relay=")) or part.startswith(kept + "="))
        home = tempfile.mkdtemp(dir=self.folder)
        quiet = {"PUDN_NO_DISCOVERY": "1"}
        daemon = subprocess.Popen(["ip", "netns", "exec", self.far, self.command, "daemon"], stdout=subprocess.PIPE, text=True,
                                  env={**os.environ, "PUDN_HOME": home, "PUDN_DOWNLOADS": home + "/files", **quiet})
        daemon.stdout.readline()
        try:
            start = time.monotonic()
            self.pudn(self.far, home, "get", link, "--detach", **quiet)
            while time.monotonic() - start < TIMEOUT:
                state = json.loads(self.pudn(self.far, home, "list", "--json", **quiet))
                item = (state["objects"] if isinstance(state, dict) else state)[0]
                if item["state"] == "seeding":
                    return time.monotonic() - start
                if item["state"] == "error":
                    raise RuntimeError(item["error"])
                time.sleep(0.02)
            raise TimeoutError(f"{kept} {self.delay} {item}")
        finally:
            daemon.terminate()
            daemon.wait()
            shutil.rmtree(home)


def run(*command):
    subprocess.run(command, check=True)


def measure(line, source, rounds):
    links = line.share(source)
    found = {}
    for name in links:
        size = os.path.getsize(os.path.join(source, name))
        ways = {"http": functools.partial(line.http, name, size, 1), "direct": functools.partial(line.get, links[name], "peer"),
                "relay": functools.partial(line.get, links[name], "relay")}
        if size > SMALL_BYTES:
            ways["ranges"] = functools.partial(line.http, name, size, PARTS)
        for way, take in ways.items():
            found[name, way] = statistics.median(take() for _ in range(rounds))
            print(f"{line.delay:.0f} ms {line.loss}% {name} {way}: {found[name, way]:.2f} s", file=sys.stderr, flush=True)
    return found


def helper(arguments):
    """The parts of a measurement that run inside a namespace. Returns whether this was one."""
    if arguments[:1] == ["--serve"]:
        os.chdir(arguments[1])
        ThreadingHTTPServer((SEED, WEB_PORT), Files).serve_forever()
    elif arguments[:1] == ["--fetch"]:
        http_fetch(arguments[1], int(arguments[2]), int(arguments[3]))
    else:
        return False
    return True


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument("command")
    options.add_argument("--lines", default="0,50,150,300,1000,150:0.1")
    options.add_argument("--rounds", type=int, default=3)
    options.add_argument("--megabytes", type=int, default=16)
    options.add_argument("--megabits", type=int, default=100)
    options.add_argument("--json", action="store_true")
    given = options.parse_args()
    folder = tempfile.mkdtemp(prefix="pudn-distance-")
    source = os.path.join(folder, "source")
    os.makedirs(source)
    for name, size in (("large", given.megabytes << 20), ("small", SMALL_BYTES)):
        with open(os.path.join(source, name), "wb") as file:
            file.write(os.urandom(size))
    lines = []
    try:
        for number, text in enumerate(given.lines.split(",")):
            lines.append(Line(number, text, os.path.abspath(given.command), folder, given.megabits))
        with ThreadPoolExecutor(len(lines)) as pool:
            results = list(pool.map(lambda line: measure(line, source, given.rounds), lines))
    finally:
        for line in lines:
            line.close()
        shutil.rmtree(folder)
    if given.json:
        print(json.dumps([{"delay": l.delay, "loss": l.loss, "seconds": {" ".join(k): round(v, 3) for k, v in r.items()}} for l, r in zip(lines, results)]))
        return
    columns = [("small", "http"), ("small", "direct"), ("small", "relay"), ("large", "http"), ("large", "ranges"), ("large", "direct"), ("large", "relay")]
    print(f"Median seconds of {given.rounds}; small is {SMALL_BYTES // 1000} kB, large is {given.megabytes} MiB, line speed {given.megabits} Mbit/s")
    print("round trip  loss" + "".join(f"{' '.join(c):>14}" for c in columns))
    for line, result in zip(lines, results):
        print(f"{line.delay:>7.0f} ms {line.loss:>4.1f}%" + "".join(f"{result[c]:>14.2f}" for c in columns))


if __name__ == "__main__" and not helper(sys.argv[1:]):
    main()
