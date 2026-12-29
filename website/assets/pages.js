/*
 * Opens the site as PUDN objects for a returning reader. A page or a file is a list of blocks
 * named by their digests. The list is checked against its root first; then every block is checked
 * as it arrives and handed on in order, so a page is read while the rest of it is on its way. A
 * block that fails is taken from another copy. When an object cannot begin, the address is
 * requested in the ordinary way.
 */
const STORE = "pudn-pages-2";
const KEPT = 600;
const PROGRAM = "{{program}}";
const CATALOGUE = "{{catalogue}}";

/* Blocks of a file asked for ahead of the one being handed on. */
const AHEAD = 6;
const DESCRIBING = /^(content-(type|length|encoding)|etag|cache-control|last-modified|age|date|vary)$/;
const TYPES = {
  css: "text/css; charset=utf-8",
  html: "text/html; charset=utf-8",
  ico: "image/x-icon",
  js: "text/javascript; charset=utf-8",
  mp4: "video/mp4",
  png: "image/png",
  svg: "image/svg+xml",
  txt: "text/plain; charset=utf-8",
  wasm: "application/wasm",
  webp: "image/webp",
  woff2: "font/woff2",
};

const digestOf = async (bytes) => [...new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))].map((octet) => octet.toString(16).padStart(2, "0")).join("");
const bytesOf = async (answer) => new Uint8Array(await answer.arrayBuffer());

async function checked(bytes, digest) {
  if ((await digestOf(bytes)) !== digest) throw new Error(`a block is not ${digest}`);
  return bytes;
}

/* A descriptor whose blocks add up to its root. */
async function described(source) {
  const found = JSON.parse(source);
  let level = await Promise.all(found.blocks.map(({ digestHex }) => digestOf(encoder.encode(`\0PUDN-LEAF-V1|${digestHex}`))));
  while (level.length > 1) {
    const pairs = level.filter((_, at) => at % 2 === 0).map((left, at) => [left, level[at * 2 + 1]]);
    level = await Promise.all(pairs.map(([left, right]) => (right ? digestOf(encoder.encode(`\x01PUDN-NODE-V1|${left}|${right}`)) : left)));
  }
  if (level[0] !== found.merkleRoot) throw new Error("the blocks do not add up to the root");
  return found;
}

/* A published block, and whether it was kept: a new one when it is missing or damaged. */
async function shared(store, digest) {
  const address = `/blocks/${digest}`;
  const kept = await store.match(address);
  if (kept) {
    try {
      return { bytes: await checked(await bytesOf(kept), digest), kept: true };
    } catch {
      /* The copy is damaged, and the fetched one replaces it. */
    }
  }
  const answer = await fetch(address);
  if (!answer.ok) throw new Error(`${address} is missing`);
  const copy = answer.clone();
  const bytes = await checked(await bytesOf(answer), digest);
  await store.put(address, copy);
  return { bytes, kept: false };
}

/* The oldest go first. A block that goes too early is only fetched again. */
async function trim(store) {
  const kept = await store.keys();
  await Promise.all(kept.slice(0, Math.max(0, kept.length - KEPT)).map((request) => store.delete(request)));
}

/* An answer whose body is the blocks in order. The first is ready before the answer exists, so an
 * object that cannot begin fails here. `end` settles when the last block was handed on. */
async function streamed(count, blockAt, headers, type, more = {}) {
  const first = await blockAt(0);
  let next = 0;
  let settle;
  const end = new Promise((resolve) => (settle = resolve));
  const body = new ReadableStream({
    async pull(controller) {
      try {
        controller.enqueue(next === 0 ? first : await blockAt(next));
        next += 1;
        if (next < count) return;
        controller.close();
        settle(true);
      } catch (problem) {
        controller.error(problem);
        settle(false);
      }
    },
    cancel: () => settle(false),
  });
  const own = new Headers([...headers].filter(([name]) => !DESCRIBING.test(name)));
  own.set("Content-Type", type);
  for (const [name, value] of Object.entries(more)) own.set(name, value);
  return { answer: new Response(body, { status: "Content-Range" in more ? 206 : 200, headers: own }), end };
}

/* Reads a body by lines and by lengths while it is still arriving. */
function reading(body) {
  const reader = body.getReader();
  let held = new Uint8Array(0);
  const more = async () => {
    const { done, value } = await reader.read();
    if (done) throw new Error("the pack ends early");
    const joined = new Uint8Array(held.length + value.length);
    joined.set(held);
    joined.set(value, held.length);
    held = joined;
  };
  const taken = (count, after = count) => {
    const bytes = held.slice(0, count);
    held = held.subarray(after);
    return bytes;
  };
  return {
    async line() {
      while (!held.includes(10)) await more();
      const end = held.indexOf(10);
      return new TextDecoder().decode(taken(end, end + 1));
    },
    async bytes(count) {
      while (held.length < count) await more();
      return taken(count);
    },
  };
}

/* What the footer of a page tells about it, until the page has asked. */
const opened = new Map();

/* A page from its pack: the frame from the kept blocks, and the rest as the pack arrives. */
async function assembled(event, store, path, pack) {
  const source = reading(pack.body);
  const { blocks, blockSize } = await described(await source.line());
  const carried = new Set(JSON.parse(await source.line()));
  const frame = new Map(blocks.filter(({ index }) => !carried.has(index)).map(({ index, digestHex }) => [index, shared(store, digestHex)]));
  for (const waiting of frame.values()) waiting.catch(() => {});
  const kept = blocks.map(() => false);
  let whole;

  const blockAt = async (at) => {
    const { length, digestHex } = blocks[at];
    try {
      if (whole) throw new Error("the pack is given up");
      if (carried.has(at)) return await checked(await source.bytes(length), digestHex);
      const held = await frame.get(at);
      kept[at] = held.kept;
      return held.bytes;
    } catch {
      /* The page itself is another copy of every block. */
      whole ??= fetch(path, { cache: "reload" }).then(bytesOf);
      return checked((await whole).slice(at * blockSize, at * blockSize + length), digestHex);
    }
  };
  const { answer, end } = await streamed(blocks.length, blockAt, pack.headers, TYPES.html);
  opened.set(event.resultingClientId, end.then((complete) => complete && { kept }));
  if (opened.size > 20) opened.delete(opened.keys().next().value);
  return { answer, end: end.then((complete) => complete && !whole) };
}

async function page(event, path) {
  const store = await caches.open(STORE);
  const address = `/pages${path.endsWith("/") ? `${path}index` : path}.pack`;
  let pack;
  try {
    pack = await fetch(address);
  } catch {
    /* Without a connection a page read before opens as it was. */
    pack = await store.match(address);
    if (!pack) throw new Error("not kept");
    return (await assembled(event, store, path, pack)).answer;
  }
  if (!pack.ok) throw new Error(`${address} is not published`);
  const copy = pack.clone();
  const { answer, end } = await assembled(event, store, path, pack);
  event.waitUntil(end.then((sound) => sound && store.put(address, copy)).then(() => trim(store)));
  return answer;
}

/* The descriptor of a file. One whose address changes with its content is asked for once. */
async function descriptorOf(store, url) {
  const address = `/pages${url.pathname}.pudn${url.search}`;
  const lasting = url.pathname.startsWith("/assets/") || url.search !== "";
  const kept = await store.match(address);
  if (kept && lasting) return kept;
  try {
    const answer = await fetch(address);
    if (answer.ok) await store.put(address, answer.clone());
    return answer;
  } catch (problem) {
    if (kept) return kept;
    throw problem;
  }
}

/* A copy of a file the browser holds from before, cut into the blocks it is made of. */
async function adopt(store, url, { blocks }) {
  const missing = await Promise.all(blocks.map(async (block) => ((await store.match(`/blocks/${block.digestHex}`)) ? [] : [block])));
  if (missing.flat().length === 0) return;
  const held = await fetch(url, { cache: "only-if-cached", mode: "same-origin" }).catch(() => undefined);
  if (!held?.ok) return;
  const whole = await bytesOf(held);
  await Promise.all(missing.flat().map(async ({ offset, length, digestHex }) => {
    const bytes = whole.slice(offset, offset + length);
    if ((await digestOf(bytes)) === digestHex) await store.put(`/blocks/${digestHex}`, new Response(bytes));
  }));
}

/* The bytes someone asked for, as the first and the last: all of them without a range. */
function wanted(range, size) {
  const [, from, to] = range?.match(/^bytes=(\d*)-(\d*)$/) ?? [];
  if (!from && !to) return { first: 0, last: size - 1 };
  if (!from) return { first: Math.max(0, size - Number(to)), last: size - 1 };
  return { first: Number(from), last: to ? Math.min(Number(to), size - 1) : size - 1 };
}

/* A style, a script, a font, a picture, or a film, from its blocks. A player that skips ahead asks
 * for the bytes from there, and only the blocks that hold them are fetched. */
async function file(event, url) {
  const store = await caches.open(STORE);
  const found = await descriptorOf(store, url);
  if (!found.ok) throw new Error(`${url.pathname} is not published as an object`);
  const { headers } = found;
  const object = await described(await found.text());
  await adopt(store, url, object);
  const { blocks, blockSize, totalSize } = object;
  const range = event.request?.headers.get("range");
  const { first, last } = wanted(range, totalSize);
  if (first > last) return new Response(null, { status: 416, headers: { "Content-Range": `bytes */${totalSize}` } });
  const from = Math.floor(first / blockSize);
  const until = Math.floor(last / blockSize) + 1;
  const watcher = range ? await self.clients.get(event.clientId) : undefined;
  let whole;
  const blockOf = async ({ index, offset, length, digestHex }) => {
    try {
      const { bytes, kept } = await shared(store, digestHex);
      watcher?.postMessage({ film: url.pathname, count: blocks.length, index, kept });
      return bytes;
    } catch {
      /* The file itself is another copy of every block. */
      whole ??= fetch(url, { cache: "reload" }).then(bytesOf);
      return checked((await whole).slice(offset, offset + length), digestHex);
    }
  };
  const asked = new Map();
  const ask = (at) => {
    if (at >= until || asked.has(at)) return;
    const waiting = blockOf(blocks[at]);
    waiting.catch(() => {});
    asked.set(at, waiting);
  };
  const blockAt = async (place) => {
    const at = from + place;
    for (let ahead = at; ahead < at + AHEAD; ahead += 1) ask(ahead);
    const bytes = await asked.get(at);
    asked.set(at, undefined);
    const start = at * blockSize;
    return bytes.subarray(Math.max(0, first - start), Math.min(bytes.length, last + 1 - start));
  };
  const { answer, end } = await streamed(until - from, blockAt, headers, TYPES[url.pathname.split(".").pop()], {
    "Accept-Ranges": "bytes",
    "Content-Length": String(last - first + 1),
    ...(range ? { "Content-Range": `bytes ${first}-${last}/${totalSize}` } : {}),
  });
  event.waitUntil(end.then(() => trim(store)));
  return answer;
}

/* The program and the catalogue behind the search page, once both are here. */
let searching;
const load = (event) => {
  searching ??= Promise.all([PROGRAM, CATALOGUE].map(async (path) => bytesOf(await file(event, new URL(path, self.location)))))
    .then(async ([program, catalogue]) => ({ program: await WebAssembly.compile(program), catalogue }))
    .catch((problem) => {
      searching = undefined;
      throw problem;
    });
  return searching;
};

/* The search page is answered here when the program was kept. The first time the server answers,
 * and the program is fetched meanwhile. */
async function explore(event, url) {
  const store = await caches.open(STORE);
  const kept = await Promise.all([PROGRAM, CATALOGUE].map((path) => store.match(`/pages${path}.pudn`)));
  if (!kept.every(Boolean)) {
    /* This page comes from the server, so nothing is told to it about the blocks. */
    const apart = { waitUntil: (work) => event.waitUntil(work), resultingClientId: "" };
    event.waitUntil(Promise.all([load(apart), page(apart, "/explore").then((shell) => shell.text())]).catch(() => {}));
    throw new Error("the program is not here yet");
  }
  const [{ program, catalogue }, shell] = await Promise.all([load(event), page(event, "/explore")]);
  const { headers } = shell;
  const [before, after] = (await shell.text()).split(SLOT);
  if (after === undefined) throw new Error("the shell has no slot");
  const { status, markup } = render(program, catalogue, "explore", url.search.slice(1, 512));
  return new Response(before + markup + after, { status, headers });
}

self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (event) => event.waitUntil(caches.keys().then((names) => Promise.all(names.filter((name) => name !== STORE).map((name) => caches.delete(name)))).then(() => self.clients.claim())));
/* A page that came in the ordinary way, on a first visit or a forced reload, is taken in as an object
 * afterwards: its blocks are fetched, checked, and kept, so it opens from them from then on. */
async function takenIn(event, { id, url }) {
  const { pathname } = new URL(url);
  if (pathname === "/explore") return null;
  const apart = { waitUntil: (work) => event.waitUntil(work), resultingClientId: id };
  await (await page(apart, pathname)).arrayBuffer();
  const told = await opened.get(id);
  return told && { ...told, after: true };
}
self.addEventListener("message", (event) => {
  const { source, ports: [port] } = event;
  const telling = Promise.resolve(opened.get(source.id) ?? takenIn(event, source)).catch(() => null);
  event.waitUntil(telling.then((told) => {
    port?.postMessage(told || null);
    opened.delete(source.id);
  }));
});
self.addEventListener("fetch", (event) => {
  const { request } = event;
  const url = new URL(request.url);
  if (request.method !== "GET" || url.origin !== self.location.origin) return;
  const extension = url.pathname.match(/\.(\w+)$/)?.[1];
  const opening = request.mode === "navigate"
    ? extension === undefined && (url.pathname === "/explore" ? explore : () => page(event, url.pathname))
    : /^\/(assets|public)\//.test(url.pathname) && extension in TYPES && file;
  if (opening) event.respondWith(opening(event, url).catch(() => fetch(request)));
});
