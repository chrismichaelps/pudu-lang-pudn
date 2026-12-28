#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Chris M. Perez Santiago
"""
P2 Independent Cross-Implementation Wire & Merkle Conformance Verifier.

Implements PUDN SHA-256 block hashing, domain-separated Merkle tree reduction,
.pudn descriptor validation, and HTTP/1.1 206 Partial Content verification in
pure Python 3 standard library (zero shared C or Pudu code) to prove wire and
cryptographic interoperability against the C11 pudn_node / pudn_player binaries.
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request

BLOCK_SIZE = 16384


def pudn_merkle_root(block_hex_digests: list[str]) -> str:
    """Independent Python implementation of PUDN domain-separated SHA-256 Merkle tree."""
    if not block_hex_digests:
        return hashlib.sha256(b"PUDN-EMPTY-V1").hexdigest()
    level = [
        hashlib.sha256(b"\x00PUDN-LEAF-V1|" + h.encode("ascii")).hexdigest()
        for h in block_hex_digests
    ]
    while len(level) > 1:
        nxt = []
        for i in range(0, len(level), 2):
            if i + 1 < len(level):
                node_in = (
                    b"\x01PUDN-NODE-V1|"
                    + level[i].encode("ascii")
                    + b"|"
                    + level[i + 1].encode("ascii")
                )
                nxt.append(hashlib.sha256(node_in).hexdigest())
            else:
                nxt.append(level[i])
        level = nxt
    return level[0]


def main() -> int:
    lab_dir = os.path.dirname(os.path.abspath(__file__))
    player_dir = os.path.dirname(lab_dir)
    node_bin = os.path.join(player_dir, "pudn_node")
    player_bin = os.path.join(player_dir, "pudn_player")

    tmp = tempfile.mkdtemp(prefix="pudn_conformance_")
    procs = []
    try:
        # 1. Generate deterministic 100 KiB multi-block payload
        payload = bytes((i * 173 + 41) & 0xFF for i in range(100 * 1024))
        in_path = os.path.join(tmp, "interop.bin")
        pudn_path = os.path.join(tmp, "interop.pudn")
        with open(in_path, "wb") as f:
            f.write(payload)

        # 2. Publish via C11 pudn_node
        seed_proc = subprocess.Popen(
            [
                node_bin,
                "seed",
                "--data-dir",
                os.path.join(tmp, "seed_store"),
                "--peer-port",
                "7511",
                "--input",
                in_path,
                "--out-pudn",
                pudn_path,
            ],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        procs.append(seed_proc)
        for _ in range(50):
            if os.path.exists(pudn_path) and os.path.getsize(pudn_path) > 0:
                break
            time.sleep(0.05)
        assert os.path.exists(pudn_path), "C11 pudn_node did not generate interop.pudn"

        # 3. Independently verify every block digest and Merkle root in pure Python
        with open(pudn_path, "r", encoding="utf-8") as f:
            desc = json.load(f)

        py_digests = []
        for off in range(0, len(payload), BLOCK_SIZE):
            py_digests.append(hashlib.sha256(payload[off : off + BLOCK_SIZE]).hexdigest())

        c_digests = [b["digestHex"] for b in desc["blocks"]]
        assert c_digests == py_digests, "Block digest mismatch between C11 and Python!"

        py_root = pudn_merkle_root(py_digests)
        assert desc["merkleRoot"] == py_root, (
            f"Merkle root mismatch: C11={desc['merkleRoot']} vs Python={py_root}"
        )
        assert desc["objectId"] == f"pudn:obj:v1:sha256-v1:{py_root}"
        print(
            f"  [OK] P2-CONFORM-01: Independent Python Merkle root & {len(py_digests)} block digests match C11 bit-exact"
        )

        # 4. Independently stream via HTTP/1.1 206 Partial Content from C11 pudn_player
        srv_proc = subprocess.Popen(
            [player_bin, in_path, "--pudn", pudn_path, "--port", "8791"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
        )
        procs.append(srv_proc)

        status = None
        last_err = None
        for _ in range(30):
            if srv_proc.poll() is not None:
                err_out = srv_proc.stderr.read().decode("utf-8", errors="replace") if srv_proc.stderr else ""
                raise RuntimeError(
                    f"pudn_player exited early (rc={srv_proc.returncode}): {err_out.strip()}"
                )
            try:
                with urllib.request.urlopen("http://127.0.0.1:8791/api/status", timeout=1) as r:
                    status = json.loads(r.read().decode("utf-8"))
                break
            except Exception as exc:
                last_err = exc
                time.sleep(0.1)
        if status is None:
            raise RuntimeError(f"pudn_player did not become ready on port 8791: {last_err}")
        assert status["objectId"] == desc["objectId"]

        req = urllib.request.Request(
            "http://127.0.0.1:8791/stream/interop.bin",
            headers={"Range": "bytes=16384-20479"},
        )
        with urllib.request.urlopen(req, timeout=3) as r:
            assert r.status == 206, f"Expected HTTP 206, got {r.status}"
            body = r.read()
        assert body == payload[16384:20480], "HTTP 206 byte-range mismatch!"
        print(
            "  [OK] P2-CONFORM-02: Independent Python client verified C11 HTTP 206 Range stream & JSON API"
        )
        print("P2 CROSS-IMPLEMENTATION CONFORMANCE SUITE PASSED.")
        return 0
    finally:
        for p in procs:
            p.terminate()
        for p in procs:
            try:
                p.wait(timeout=2)
            except Exception:
                p.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
