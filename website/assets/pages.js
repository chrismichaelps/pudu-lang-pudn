/*
 * Opens the site as PUDN objects for a returning reader. A page or a file is a list of blocks
 * named by their digests. The list is checked against its root first; then every block is checked
 * as it arrives and handed on in order, so a page is read while the rest of it is on its way. A
 * block that fails is taken from another copy. When an object cannot begin, the address is
 * requested in the ordinary way.
 *
 * A page that was kept opens from this device, and nothing waits for the network. The name of the
 * edition is part of this file, which browsers compare with the published one behind every visit.
 * With a new edition a new copy of this program starts, and the pages of the old one go.
 */
const STORE = "pudn-pages-2";
const EDITION = "pudn-edition-{{edition}}";
const KEPT = 600;

/* What is held in memory while this program runs: blocks already checked, and small files made of them. */
const HELD_BLOCKS = 200;
const HELD_FILES = 24;
const SMALL = 262144;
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
  json: "application/json",
  mp4: "video/mp4",
  png: "image/png",
  pudn: "application/json",
  svg: "image/svg+xml",
  txt: "text/plain; charset=utf-8",
  wasm: "application/wasm",
  webmanifest: "application/manifest+json",
  webp: "image/webp",
  woff2: "font/woff2",
  xml: "application/xml",
  yml: "text/yaml; charset=utf-8",
};

/* Files whose type says more than their ending does. */
const NAMED = { "/blog/feed.xml": "application/atom+xml; charset=utf-8", "/links.json": "application/speculationrules+json" };
const typeOf = (path) => NAMED[path] ?? TYPES[path.split(".").pop()];

/* Every file of the site is published as an object. What carries the objects, and this program, are not opened from one. */
const CARRIERS = /^\/(blocks|pages)\/|^\/pages\.js$/;
const isFile = (path) => {
  const ending = path.match(/\.(\w+)$/)?.[1];
  return ending !== undefined && ending !== "html" && Object.hasOwn(TYPES, ending) && !CARRIERS.test(path);
};

const digestOf = async (bytes) => [...new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))].map((octet) => octet.toString(16).padStart(2, "0")).join("");
const bytesOf = async (answer) => new Uint8Array(await answer.arrayBuffer());

async function checked(bytes, digest) {
  if ((await digestOf(bytes)) !== digest) throw new Error(`a block is not ${digest}`);
  return bytes;
}

/* An address of this site. A path such as `//host/x` would name another one. */
function here(path) {
  const url = new URL(path, self.location.origin);
  if (url.origin !== self.location.origin) throw new Error(`${path} is not an address of this site`);
  return url.href;
}

/* Something to hold, the oldest going first. */
function hold(held, most, key, value) {
  held.set(key, value);
  if (held.size > most) held.delete(held.keys().next().value);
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

const heldBlocks = new Map();

/* What became of the blocks of each open page, for developer tools that ask with `watch`. It is kept
 * in memory and for a while, since a page is put together before anything in it can ask. */
const TOLD_PAGES = 12;
const TOLD_MOST = 4000;
const journals = new Map();

function journalOf(id) {
  if (!journals.has(id)) hold(journals, TOLD_PAGES, id, { roots: new Set(), waiting: [], port: undefined });
  return journals.get(id);
}

function noted(journal, entry) {
  const dated = { ...entry, at: performance.timeOrigin + performance.now() };
  if (journal.port) return journal.port.postMessage([dated]);
  /* The newest blocks stay, and every description, without which no block can be placed. */
  if (journal.waiting.push(dated) > TOLD_MOST) journal.waiting = journal.waiting.filter(({ object }, at) => object || at >= TOLD_MOST / 4);
}

/* Tells of each block of an object, by its place and whether it was on this device. In `part` only some blocks are asked for. */
function telling(id, path, { blocks, totalSize, merkleRoot, publisherKey }, part = false) {
  if (!id) return () => {};
  const journal = journalOf(id);
  if (!journal.roots.has(path + merkleRoot)) {
    journal.roots.add(path + merkleRoot);
    noted(journal, { path, object: { blocks, totalSize, merkleRoot, publisherKey }, part });
  }
  return (index, kept) => noted(journalOf(id), { path, index, kept });
}

/* A published block, and whether it was kept: a new one when it is missing or damaged. */
async function shared(store, digest) {
  const held = heldBlocks.get(digest);
  if (held) return { bytes: held, kept: true };
  const found = await stored(store, digest);
  if (found.bytes.length <= 16384) hold(heldBlocks, HELD_BLOCKS, digest, found.bytes);
  return found;
}

async function stored(store, digest) {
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

/* A page from its pack: the frame from the kept blocks, and the rest as the pack arrives, or from
 * this device when the pack `isHere`. */
async function assembled(event, store, path, pack, isHere = false) {
  const source = reading(pack.body);
  const object = await described(await source.line());
  const { blocks, blockSize } = object;
  const tell = telling(event.resultingClientId, path, object);
  const carried = new Set(JSON.parse(await source.line()));
  const frame = new Map(blocks.filter(({ index }) => !carried.has(index)).map(({ index, digestHex }) => [index, shared(store, digestHex).then((held) => {
    tell(index, held.kept);
    return held;
  })]));
  for (const waiting of frame.values()) waiting.catch(() => {});
  const kept = blocks.map(() => false);
  let whole;

  const blockAt = async (at) => {
    const { length, digestHex } = blocks[at];
    try {
      if (whole) throw new Error("the pack is given up");
      if (carried.has(at)) {
        const own = await checked(await source.bytes(length), digestHex);
        tell(at, isHere);
        return own;
      }
      const held = await frame.get(at);
      kept[at] = held.kept;
      return held.bytes;
    } catch {
      /* The page itself is another copy of every block. */
      whole ??= fetch(here(path), { cache: "reload" }).then(bytesOf);
      const copy = await checked((await whole).slice(at * blockSize, at * blockSize + length), digestHex);
      tell(at, false);
      return copy;
    }
  };
  const { answer, end } = await streamed(blocks.length, blockAt, pack.headers, TYPES.html);
  hold(opened, 20, event.resultingClientId, end.then((complete) => complete && { kept }));
  return { answer, end: end.then((complete) => complete && !whole) };
}

const packOf = (path) => `/pages${path.endsWith("/") ? `${path}index` : path}.pack`;

/* A kept page, all at once: every block of it is on this device. */
async function reopened(event, store, path, pack) {
  const bytes = await bytesOf(pack);
  const first = bytes.indexOf(10);
  const second = bytes.indexOf(10, first + 1);
  const read = (from, to) => new TextDecoder().decode(bytes.subarray(from, to));
  const object = await described(read(0, first));
  const { blocks } = object;
  const carried = new Set(JSON.parse(read(first + 1, second)));
  let at = second + 1;
  const parts = await Promise.all(blocks.map(({ index, length, digestHex }) => {
    if (!carried.has(index)) return shared(store, digestHex);
    at += length;
    return checked(bytes.subarray(at - length, at), digestHex).then((own) => ({ bytes: own, kept: true }));
  }));
  const kept = parts.map((part) => part.kept);
  const tell = telling(event.resultingClientId, path, object);
  kept.forEach((isKept, index) => tell(index, isKept));
  hold(opened, 20, event.resultingClientId, Promise.resolve({ kept }));
  const headers = new Headers([...pack.headers].filter(([name]) => !DESCRIBING.test(name)));
  headers.set("Content-Type", TYPES.html);
  return new Response(new Blob(parts.map((part) => part.bytes)), { headers });
}

/* A page: the kept copy when there is one, unless the reader asks for the page anew. */
async function page(event, path) {
  const [store, edition] = await Promise.all([caches.open(STORE), caches.open(EDITION)]);
  const address = packOf(path);
  const kept = await edition.match(address);
  const anew = /^(no-cache|reload)$/.test(event.request?.cache);
  if (kept && !anew) {
    try {
      return await reopened(event, store, path, kept);
    } catch {
      /* The copy is damaged, and the fetched one replaces it. */
    }
  }
  let pack;
  try {
    pack = await fetch(here(address));
  } catch (problem) {
    /* Without a connection a page read before opens as it was. */
    const again = await edition.match(address);
    if (!again) throw problem;
    return (await assembled(event, store, path, again, true)).answer;
  }
  if (!pack.ok) throw new Error(`${address} is not published`);
  const copy = pack.clone();
  const { answer, end } = await assembled(event, store, path, pack);
  event.waitUntil(end.then((sound) => sound && edition.put(address, copy)).then(() => trim(store)));
  return answer;
}

/* Keeps a page someone may open next, with the blocks it shares. It is checked when it opens. The
 * open page `id` is told of it. */
async function foreseen(path, id) {
  const [store, edition] = await Promise.all([caches.open(STORE), caches.open(EDITION)]);
  const address = packOf(path);
  if (await edition.match(address)) return;
  const pack = await fetch(here(address), { priority: "low" });
  if (!pack.ok) return;
  const copy = pack.clone();
  const [description, places] = (await pack.text()).split("\n", 2);
  const object = await described(description);
  const tell = telling(id, path, object);
  const carried = new Set(JSON.parse(places));
  for (const index of carried) tell(index, false);
  await Promise.all(object.blocks.filter(({ index }) => !carried.has(index)).map(async ({ index, digestHex }) => tell(index, (await shared(store, digestHex)).kept)));
  await edition.put(address, copy);
}

/* The descriptor of a file. One whose address changes with its content is asked for once. */
async function descriptorOf(store, url) {
  const address = `/pages${url.pathname}.pudn${url.search}`;
  const lasting = url.pathname.startsWith("/assets/") || url.search !== "";
  const kept = await store.match(address);
  if (kept && lasting) return { found: kept, known: true };
  try {
    const answer = await fetch(address);
    if (answer.ok) await store.put(address, answer.clone());
    return { found: answer, known: false };
  } catch (problem) {
    if (kept) return { found: kept, known: true };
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

const heldFiles = new Map();

/* A style, a script, a font, a picture, or a film, from its blocks. A player that skips ahead asks
 * for the bytes from there, and only the blocks that hold them are fetched. */
async function file(event, url) {
  const range = event.request?.headers.get("range");
  const held = range ? undefined : heldFiles.get(url.href);
  if (held) {
    const tell = telling(event.clientId, url.pathname, held.object);
    for (const { index } of held.object.blocks) tell(index, true);
    return new Response(held.bytes, { headers: held.headers });
  }
  const store = await caches.open(STORE);
  const { found, known } = await descriptorOf(store, url);
  if (!found.ok) throw new Error(`${url.pathname} is not published as an object`);
  const { headers } = found;
  const object = await described(await found.text());
  if (!known) await adopt(store, url, object);
  const { blocks, blockSize, totalSize } = object;
  const { first, last } = wanted(range, totalSize);
  if (first > last) return new Response(null, { status: 416, headers: { "Content-Range": `bytes */${totalSize}` } });
  const from = Math.floor(first / blockSize);
  const until = Math.floor(last / blockSize) + 1;
  const tell = telling(event.clientId, url.pathname, object, Boolean(range));
  const watcher = range ? await self.clients.get(event.clientId) : undefined;
  let whole;
  const blockOf = async ({ index, offset, length, digestHex }) => {
    try {
      const { bytes, kept } = await shared(store, digestHex);
      watcher?.postMessage({ film: url.pathname, count: blocks.length, index, kept });
      tell(index, kept);
      return bytes;
    } catch {
      /* The file itself is another copy of every block. */
      whole ??= fetch(url, { cache: "reload" }).then(bytesOf);
      const copy = await checked((await whole).slice(offset, offset + length), digestHex);
      tell(index, false);
      return copy;
    }
  };
  const asked = new Map();
  const ask = (at) => {
    if (at >= until || asked.has(at)) return;
    const waiting = blockOf(blocks[at]);
    waiting.catch(() => {});
    asked.set(at, waiting);
  };
  const type = typeOf(url.pathname);
  if (!range && totalSize <= SMALL) {
    const bytes = await bytesOf(new Response(new Blob(await Promise.all(blocks.map(blockOf)))));
    const own = new Headers([...headers].filter(([name]) => !DESCRIBING.test(name)));
    own.set("Content-Type", type);
    if (url.pathname.startsWith("/assets/") || url.search !== "") hold(heldFiles, HELD_FILES, url.href, { bytes, headers: own, object });
    event.waitUntil(trim(store));
    return new Response(bytes, { headers: own });
  }
  const blockAt = async (place) => {
    const at = from + place;
    for (let ahead = at; ahead < at + AHEAD; ahead += 1) ask(ahead);
    const bytes = await asked.get(at);
    asked.set(at, undefined);
    const start = at * blockSize;
    return bytes.subarray(Math.max(0, first - start), Math.min(bytes.length, last + 1 - start));
  };
  const { answer, end } = await streamed(until - from, blockAt, headers, type, {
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

/* Tells the pages that are open whether the new edition holds another text of theirs. */
async function announced(old) {
  const edition = await caches.open(EDITION);
  await Promise.all((await self.clients.matchAll({ type: "window" })).map(async (client) => {
    const { pathname } = new URL(client.url);
    const before = await old.match(packOf(pathname));
    if (!before) return;
    await foreseen(pathname);
    const now = await edition.match(packOf(pathname));
    const [was, is] = await Promise.all([before, now].map(async (pack) => (await pack?.text())?.split("\n", 1)[0]));
    if (is && was !== is) client.postMessage({ newer: true });
  }));
}

async function begin() {
  const names = (await caches.keys()).filter((name) => name !== STORE && name !== EDITION);
  const old = names.find((name) => name.startsWith("pudn-edition-"));
  await self.clients.claim();
  if (old) await announced(await caches.open(old)).catch(() => {});
  await Promise.all(names.map((name) => caches.delete(name)));
}

self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (event) => event.waitUntil(begin()));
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

/* The files that page came with, taken in the same way. The browser still holds them, so what is
 * checked is what it was given. A film arrives by its parts when it plays. */
const FIRST_FILES = 64;
async function filesTakenIn(event, { id }, names) {
  const apart = { waitUntil: (work) => event.waitUntil(work), clientId: id };
  const urls = names.slice(0, FIRST_FILES).map((name) => new URL(String(name), self.location.origin))
    .filter(({ origin, pathname }) => origin === self.location.origin && isFile(pathname) && !pathname.endsWith(".mp4"));
  await Promise.all(urls.map((url) => file(apart, url).then((answer) => answer.arrayBuffer()).catch(() => {})));
}

self.addEventListener("message", (event) => {
  if (event.origin !== self.location.origin) return;
  const { data, source, ports: [port] } = event;
  if (data?.watch && port) {
    const journal = journalOf(source.id);
    journal.port = port;
    port.postMessage(journal.waiting.splice(0));
  }
  if (Array.isArray(data?.soon)) {
    event.waitUntil(Promise.all(data.soon.slice(0, 16).map((path) => foreseen(String(path), source.id).catch(() => {}))));
    return;
  }
  if (Array.isArray(data?.files)) event.waitUntil(filesTakenIn(event, source, data.files).catch(() => {}));
  if (!port) return; /* Files that came later. The page itself was asked about before */
  const answer = Promise.resolve(opened.get(source.id) ?? takenIn(event, source)).catch(() => null);
  event.waitUntil(answer.then((told) => {
    port?.postMessage(told || null);
    opened.delete(source.id);
  }));
});
self.addEventListener("fetch", (event) => {
  const { request } = event;
  const url = new URL(request.url);
  if (request.method !== "GET" || url.origin !== self.location.origin) return;
  const isPage = request.mode === "navigate" && !/\.\w+$/.test(url.pathname);
  const opening = isPage ? (url.pathname === "/explore" ? explore : () => page(event, url.pathname)) : isFile(url.pathname) && file;
  if (!opening) return;
  event.respondWith(opening(event, url).catch(() => {
    /* The reader is served all the same, and developer tools are told that this one is no object. */
    const id = event.resultingClientId || event.clientId;
    if (id) noted(journalOf(id), { path: url.pathname, plain: true });
    return fetch(request);
  }));
});
