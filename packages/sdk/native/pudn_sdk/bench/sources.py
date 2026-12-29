#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
"""Times downloads from many slow sources, and by many downloaders, beside plain HTTP.

Runs as root on Linux with iproute2. Every computer is a network namespace on a
shared switch, and may send no faster than its upload speed.

  sources.py <pudn command> [--rounds 3] [--megabytes 16] [--upload 10] [--trip 40]

Upload is in Mbit/s, as homes have it, and trip is the round trip in milliseconds.
"""
import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor

from distance import PEER_PORT, SEED, TIMEOUT, WEB_PORT, run

HELPER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "distance.py")
FAST = 1000
QUIET = {"PUDN_NO_DISCOVERY": "1"}


class Computer:
    def __init__(self, network, number, upload):
        self.network, self.address, self.name = network, f"10.9.0.{number}", f"{network.name}-{number}"
        self.home, self.children = os.path.join(network.folder, self.name), []
        os.makedirs(self.home)
        run("ip", "netns", "add", self.name)
        run("ip", "-n", self.name, "link", "set", "lo", "up")
        run("ip", "link", "add", "cable", "netns", self.name, "type", "veth", "peer", "name", f"port{number}", "netns", network.name)
        run("ip", "-n", network.name, "link", "set", f"port{number}", "master", "switch", "up")
        run("ip", "-n", self.name, "address", "add", self.address + "/24", "dev", "cable")
        run("ip", "-n", self.name, "link", "set", "cable", "up")
        run("ip", "netns", "exec", self.name, "tc", "qdisc", "add", "dev", "cable", "root", "netem", "delay", f"{network.trip / 2}ms", "rate", f"{upload}mbit", "limit", "20000")

    def environment(self):
        return {**os.environ, **QUIET, "PUDN_HOME": self.home, "PUDN_DOWNLOADS": self.home + "/files", "PUDN_ADVERTISE": f"{self.address}:{PEER_PORT}"}

    def start(self, *command):
        self.children.append(subprocess.Popen(["ip", "netns", "exec", self.name, *command], stdout=subprocess.PIPE, text=True, env=self.environment()))
        return self.children[-1]

    def pudn(self, *arguments):
        return subprocess.run(["ip", "netns", "exec", self.name, self.network.command, *arguments], check=True, capture_output=True, text=True, env=self.environment()).stdout

    def open(self):
        self.start(self.network.command, "daemon").stdout.readline()

    def share(self, path):
        self.open()
        return self.pudn("share", path).split()[-1]

    def sent(self):
        """Bytes this computer has put on its cable."""
        told = subprocess.run(["ip", "-n", self.name, "-s", "-j", "link", "show", "cable"], check=True, capture_output=True, text=True).stdout
        return json.loads(told)[0]["stats64"]["tx"]["bytes"]

    def fetch(self, size):
        """Seconds that one HTTP request takes."""
        return float(subprocess.run(["ip", "netns", "exec", self.name, sys.executable, HELPER, "--fetch", f"http://{SEED}:{WEB_PORT}/film", str(size), "1"],
                                    check=True, capture_output=True, text=True).stdout)

    def get(self, links):
        """Seconds from the first link to every verified byte. The session must be open."""
        began = time.monotonic()
        for link in links:
            self.pudn("get", link, "--detach")
        while time.monotonic() - began < TIMEOUT:
            state = json.loads(self.pudn("list", "--json"))
            item = (state["objects"] if isinstance(state, dict) else state)[0]
            if item["state"] == "seeding":
                return time.monotonic() - began
            if item["state"] == "error":
                raise RuntimeError(item["error"])
            time.sleep(0.05)
        raise TimeoutError(str(item))

    def close(self):
        for child in self.children:
            child.terminate()
        for child in self.children:
            child.wait()
        run("ip", "netns", "delete", self.name)


class Network:
    """Computers on one switch: sources first, then those that download."""

    def __init__(self, name, given, folder, uploads, getters, getter_upload):
        self.name, self.command, self.trip, self.folder = f"pudn-{name}", os.path.abspath(given.command), given.trip, os.path.join(folder, name)
        self.source = os.path.join(folder, "source", "film")
        self.computers = []
        os.makedirs(self.folder)
        run("ip", "netns", "add", self.name)
        run("ip", "-n", self.name, "link", "add", "switch", "type", "bridge")
        run("ip", "-n", self.name, "link", "set", "switch", "up")
        for number, upload in enumerate([*uploads, *[getter_upload] * getters], 1):
            self.computers.append(Computer(self, number, upload))
        self.sources, self.getters = self.computers[:len(uploads)], self.computers[len(uploads):]

    def close(self):
        for computer in self.computers:
            computer.close()
        run("ip", "netns", "delete", self.name)
        shutil.rmtree(self.folder)

    def links(self):
        """As many links as it takes to name every source, eight in each."""
        with ThreadPoolExecutor(len(self.sources)) as pool:
            links = list(pool.map(lambda one: one.share(self.source), self.sources))
        base = links[0].split("&peer=")[0]
        peers = [f"&peer={one.address}:{PEER_PORT}" for one in self.sources]
        return [base + "".join(peers[at:at + 8]) for at in range(0, len(peers), 8)]

    def race(self, take):
        """Seconds until the last downloader is done, and the bytes the first source sent."""
        before = self.sources[0].sent()
        with ThreadPoolExecutor(len(self.getters)) as pool:
            took = max(pool.map(take, self.getters))
        return took, self.sources[0].sent() - before


def measure(name, given, folder, uploads, getters=1, getter_upload=FAST, http=False):
    """One download by each getter in a network of its own."""
    size = given.megabytes << 20
    network = Network(name, given, folder, uploads, getters, getter_upload)
    try:
        if http:
            network.sources[0].start(sys.executable, HELPER, "--serve", os.path.dirname(network.source))
            time.sleep(1)
            return network.race(lambda one: one.fetch(size))
        links = network.links()
        for one in network.getters:
            one.open()
        return network.race(lambda one: one.get(links))
    finally:
        network.close()


def main():
    options = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    options.add_argument("command")
    options.add_argument("--rounds", type=int, default=3)
    options.add_argument("--megabytes", type=int, default=16)
    options.add_argument("--upload", type=int, default=10)
    options.add_argument("--trip", type=int, default=40)
    options.add_argument("--together", type=int, default=6, help="how many cases run side by side")
    options.add_argument("--only", default="", help="cases whose name contains this")
    options.add_argument("--json", action="store_true")
    given = options.parse_args()
    up = given.upload
    cases = {"HTTP, 1 server": {"uploads": [up], "http": True}}
    cases |= {f"PUDN, {n} source{'s' * (n > 1)}": {"uploads": [up] * n} for n in (1, 2, 4, 8, 16)}
    cases["PUDN, 4 sources, one at a tenth"] = {"uploads": [up / 10, up, up, up]}
    cases["PUDN, 1 source at a tenth, 1 whole"] = {"uploads": [up / 10, up]}
    cases["HTTP, 8 downloaders"] = {"uploads": [up], "getters": 8, "getter_upload": up, "http": True}
    cases["PUDN, 8 downloaders"] = {"uploads": [up], "getters": 8, "getter_upload": up}
    folder = tempfile.mkdtemp(prefix="pudn-sources-")
    os.makedirs(os.path.join(folder, "source"))
    with open(os.path.join(folder, "source", "film"), "wb") as file:
        file.write(os.urandom(given.megabytes << 20))
    found = {}
    try:
        # The kernel keeps every line far below what the computer can do, so cases may run side by side
        with ThreadPoolExecutor(given.together) as pool:
            chosen = [(number, name) for number, name in enumerate(cases) if given.only in name]
            chosen.sort(key=lambda one: -cases[one[1]].get("getters", 1))
            runs = {name: [pool.submit(measure, f"{number}-{turn}", given, folder, **cases[name]) for turn in range(given.rounds)] for number, name in chosen}
            for _, name in sorted(chosen):
                found[name] = [one.result() for one in runs[name]]
                print(f"{name}: {[round(took, 2) for took, _ in found[name]]} s", file=sys.stderr, flush=True)
    finally:
        shutil.rmtree(folder)
    size = given.megabytes << 20
    rows = [(name, statistics.median(took for took, _ in all_of), statistics.median(sent for _, sent in all_of) / size) for name, all_of in found.items()]
    if given.json:
        print(json.dumps([{"case": name, "seconds": round(took, 3), "firstSourceCopies": round(sent, 3)} for name, took, sent in rows]))
        return
    print(f"Median of {given.rounds}; {given.megabytes} MiB, {up} Mbit/s upload each, {given.trip} ms round trip")
    print(f"{'':36}{'seconds':>9}{'Mbit/s':>9}  copies sent by the first source")
    for name, took, sent in rows:
        print(f"{name:36}{took:>9.2f}{size * 8 / took / 1e6:>9.1f}{sent:>9.2f}")


if __name__ == "__main__":
    main()
