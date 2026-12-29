// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Serves the built site the way its host does (HTTP/2, compression, entity tags), after a fixed wait.
import { execFileSync } from "node:child_process";
import { createHash, X509Certificate } from "node:crypto";
import { existsSync, readFileSync, statSync } from "node:fs";
import { createSecureServer } from "node:http2";
import { extname, join } from "node:path";
import { brotliCompressSync, constants } from "node:zlib";

const TYPES = { ".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css; charset=utf-8", ".pudn": "application/json",
  ".json": "application/json", ".svg": "image/svg+xml", ".png": "image/png", ".webp": "image/webp", ".woff2": "font/woff2", ".wasm": "application/wasm", ".ico": "image/x-icon", ".mp4": "video/mp4" };
const PLAIN = new Set([".png", ".webp", ".woff2", ".mp4", ".ico"]);

function certificate(folder) {
  const [key, cert] = [join(folder, "key.pem"), join(folder, "cert.pem")];
  execFileSync("openssl", ["req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=localhost", "-keyout", key, "-out", cert], { stdio: "ignore" });
  return { key: readFileSync(key), cert: readFileSync(cert) };
}

/** `objects: false` hides the worker, so pages open in the ordinary way. */
export async function serve(site, folder, { wait, objects }) {
  const secret = certificate(folder);
  const held = new Map();
  const exchanged = new Map();
  const editions = [];
  const tally = { requests: 0, bytes: 0, paths: [] };
  const find = (asked) => {
    const path = exchanged.get(asked) ?? asked;
    if (held.has(path)) return held.get(path);
    const file = [path.endsWith("/") ? `${path}index.html` : path, `${path}.html`].map((at) => join(site, at)).find((at) => existsSync(at) && statSync(at).isFile());
    const kind = file && extname(file);
    const raw = file && readFileSync(file);
    const text = kind === ".js" && editions.length > 0 ? Buffer.from(String(raw).replace(/pudn-edition-\w+/, editions.at(-1))) : raw;
    const body = raw && !PLAIN.has(kind) ? brotliCompressSync(text, { params: { [constants.BROTLI_PARAM_QUALITY]: 5 } }) : raw;
    const found = file && { body, type: TYPES[kind] ?? "text/plain; charset=utf-8", packed: body !== raw, tag: `"${createHash("sha1").update(text).digest("hex")}"` };
    held.set(path, found);
    return found;
  };
  const server = createSecureServer(secret, (request, reply) => {
    const { pathname } = new URL(request.url, "https://localhost");
    const found = !objects && pathname === "/pages.js" ? undefined : find(decodeURIComponent(pathname));
    setTimeout(() => {
      tally.requests += 1;
      tally.paths.push(pathname);
      if (!found || tally.away) return reply.writeHead(404, { "content-type": "text/plain" }).end("Not found\n");
      const lasting = /^\/(assets|public|blocks)\//.test(pathname);
      const headers = { "content-type": found.type, etag: found.tag, "cache-control": lasting ? "public, max-age=31536000, immutable" : "public, max-age=0, must-revalidate" };
      if (request.headers["if-none-match"] === found.tag) return reply.writeHead(304, headers).end();
      tally.bytes += found.body.length;
      reply.writeHead(200, found.packed ? { ...headers, "content-encoding": "br" } : headers).end(found.body);
    }, wait);
  });
  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  /* A browser told to trust this key keeps answers as it does on a real site. */
  const spki = new X509Certificate(secret.cert).publicKey.export({ type: "spki", format: "der" });
  const trust = createHash("sha256").update(spki).digest("base64");
  return { trust, origin: `https://localhost:${server.address().port}`, tally,
    /* A later edition, in which some addresses hold what others did. */
    publish: (name, changes) => { editions.push(`pudn-edition-${name}`); for (const [path, other] of changes) exchanged.set(path, other); held.clear(); },
    close: () => server.close() };
}
