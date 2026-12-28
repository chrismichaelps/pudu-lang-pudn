# @pudu-lang-pudn/core

Reference implementation of the Pudu Data Network (PUDN) protocol in Pudu, accompanied by an optional C11 native library (`native/pudn_accel/`).

The package implements content-addressed block verification over domain-separated SHA-256 Merkle trees, canonical signed manifests and `.pudn` descriptor files, `pudn://` content-pinned URIs, multi-source block scheduling across local peers, caches, and HTTP byte-range origins, progressive range reads with bounded lookahead, delay-tolerant store-carry-forward bundles, causal event feeds with CRDT convergence, and tenant-scoped capability and policy enforcement.

The repository is under active development; interfaces are not yet frozen. All public entry points are exposed under the `Pudn` module root, and architectural records and module specifications are maintained in [`wiki/`](wiki/00-INDEX.md).

## Native library

Performance-critical routines (FastCDC chunking, FIPS 180-4 SHA-256, batch Merkle reduction, RFC 2104 HMAC-SHA256, RFC 5869 HKDF-SHA256, RFC 8439 ChaCha20-Poly1305 AEAD, L1-tiled XOR parity, systematic Cauchy Reed-Solomon over GF(2^8), bounded LZ77 compression, WGS-84 Haversine distance, Bloom prefiltering, and custody bitmaps) are implemented in ISO C11 under [`native/pudn_accel/`](native/pudn_accel/) and bound through Pudu's `foreign` interface. When the compiled library is absent or its ABI version does not match, `Pudn.Native.Bridge.Accel` falls back to pure-Pudu routines.

```bash
bash native/pudn_accel/build.sh
```

## Verification

The package is organized into 16 units across 10 acyclic layers declared in [`units.toml`](units.toml). Changes are checked against the compiler, formatter, linter, dependency graph, and test suites:

```bash
pudu check $(find src test tools -name '*.pudu')
pudu fmt --check src test tools
pudu lint src test tools
pudu run tools/Dag.pudu check
pudu test tools/DagTest.pudu
pudu test test
```

Contributions target `dev`. See [CONTRIBUTING.md](CONTRIBUTING.md), [SECURITY.md](SECURITY.md), and [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).

## License

[Apache-2.0](LICENSE)
