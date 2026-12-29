# Conformance

This folder holds the test vectors and an independent minimal peer for the PUDN protocol. It checks that the native engine, the JavaScript SDK, and a peer written from the specification agree on links, descriptors, signatures, the handshake, frames, relay and directory packets, and the LAN announcement.

The file `vectors.json` lists the vectors. The script `vectors.py` derives them from the rules alone, so the vectors do not depend on the engine. The file `peer.py` is a peer that uses only the Python standard library, and it exchanges objects with the other implementations. The file `check_engine.c` tests the native engine against the vectors.

Run the checks with the script in this folder:

```bash
bash packages/conformance/run.sh
```

The continuous integration runs the same script. The protocol itself is described in [SPECIFICATION.md](SPECIFICATION.md).
