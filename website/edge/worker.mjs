/* The edge host: the pages rendered for each request. A rendered page is a published shell with one slot. */
import program from "../.build/edge.wasm";
import catalogue from "../.build/catalogue.tsv";
import { SLOT, render } from "./program.mjs";

const entries = new Uint8Array(catalogue);
const shells = new Map();

/* The first runs are compiled as they go and cost several times the later ones. They happen while
 * the isolate starts, which has a time allowance of its own, and not in someone's request. */
for (const [route, text] of [["explore", "q=relay"], ["explore", "q=rleay"], ["missing", "/shrae"]]) render(program, entries, route, text);

/** A shell cut at its slot, with the headers it is published with, kept for the life of the isolate. */
async function shell(env, origin, path) {
  const held = shells.get(path);
  if (held !== undefined) return held;
  const found = await env.ASSETS.fetch(new URL(path, origin));
  const [before, after] = (await found.text()).split(SLOT);
  if (after === undefined) throw new Error(`${path} has no slot`);
  const headers = new Headers(found.headers);
  // These describe the shell, not the page it becomes.
  for (const name of ["ETag", "Content-Length", "Content-Encoding", "CF-Cache-Status"]) headers.delete(name);
  const cut = { before, after, headers };
  shells.set(path, cut);
  return cut;
}

async function rendered(env, url, route, text, path, caching) {
  const [{ status, markup }, { before, after, headers }] = [render(program, entries, route, text), await shell(env, url, path)];
  const page = new Response(before + markup + after, { status, headers });
  page.headers.set("Cache-Control", caching);
  return page;
}

function decoded(path) {
  try {
    return decodeURIComponent(path);
  } catch {
    return path;
  }
}

const explore = (env, url) => rendered(env, url, "explore", url.search.slice(1, 512), "/explore", "public, max-age=0, must-revalidate");
const missing = (env, url) => rendered(env, url, "missing", decoded(url.pathname).slice(0, 200), "/404", "no-store");

const films = new Map();

/** A published film, kept whole for the life of the isolate: there are few, and they are asked for in many parts. */
async function film(env, url) {
  const held = films.get(url.pathname);
  if (held) return held;
  const found = await env.ASSETS.fetch(new URL(url.pathname, url));
  if (!found.ok) return null;
  const headers = new Headers(found.headers);
  for (const name of ["Content-Length", "Content-Encoding", "CF-Cache-Status"]) headers.delete(name);
  headers.set("Accept-Ranges", "bytes");
  const whole = { bytes: new Uint8Array(await found.arrayBuffer()), headers };
  films.set(url.pathname, whole);
  return whole;
}

/** The part a header asks for, as its first and last byte; null for none this program reads, such as several at once. */
function partOf(range, size) {
  const [, from, to] = /^bytes=(\d*)-(\d*)$/.exec(range ?? "") ?? [];
  if (!from && !to) return null;
  if (!from) return { first: Math.max(0, size - Number(to)), last: Number(to) > 0 ? size - 1 : -1 };
  return { first: Number(from), last: to ? Math.min(Number(to), size - 1) : size - 1 };
}

/** A film, or the part of it someone asks for. */
async function parts(env, url, request) {
  const found = await film(env, url);
  if (!found) return missing(env, url);
  const { bytes } = found;
  const headers = new Headers(found.headers);
  const tag = headers.get("ETag");
  if (tag && request.headers.get("If-None-Match") === tag) return new Response(null, { status: 304, headers });
  const same = request.headers.get("If-Range");
  const part = same && same !== tag ? null : partOf(request.headers.get("Range"), bytes.length);
  if (!part) return new Response(bytes, { headers });
  if (part.first > part.last) {
    headers.set("Content-Range", `bytes */${bytes.length}`);
    return new Response(null, { status: 416, headers });
  }
  headers.set("Content-Range", `bytes ${part.first}-${part.last}/${bytes.length}`);
  return new Response(bytes.subarray(part.first, part.last + 1), { status: 206, headers });
}

/** Addresses the program answers; any other that reaches it names no published file. */
const ROUTES = new Map([["/explore", explore]]);

/** Only plain names: a film is kept by its address, and an escaped letter would be one more address of the same film. */
const FILMS = /^\/public\/[\w.-]+\.mp4$/;

/** Files a browser asks for on its own. Nobody reads an answer that says they are missing. */
const PARTS = /^\/(blocks|pages)\//;

export default {
  async fetch(request, env) {
    if (request.method !== "GET" && request.method !== "HEAD") return new Response("Method not allowed\n", { status: 405, headers: { Allow: "GET, HEAD" } });
    const url = new URL(request.url);
    if (PARTS.test(url.pathname)) return new Response("Not found\n", { status: 404 });
    const found = await (ROUTES.get(url.pathname) ?? (FILMS.test(url.pathname) ? parts : missing))(env, url, request);
    return request.method === "HEAD" ? new Response(null, found) : found;
  },
};
