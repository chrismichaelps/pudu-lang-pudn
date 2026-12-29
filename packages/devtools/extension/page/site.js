// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
/*
 * Some sites publish their pages and files as objects, and a service worker opens them from checked
 * blocks. No package runs in such a page. The worker is asked what it did with each block; one that
 * does not tell is followed by what it has kept.
 */
(() => {
  const inspector = globalThis[Symbol.for('pudn.inspector')];
  const KEPT = 1;
  const SITE = 2;
  const MAX_FILES = 64;
  const ANSWER_MS = 400;
  const seen = new Map();
  const plain = new Set();
  let looking = false;
  let turn = Promise.resolve();

  const packOf = (path) => `/pages${path.endsWith('/') ? `${path}index` : path}.pack`;

  /** Begins to report an object, unless this one is reported already. */
  function tell(path, { blocks, totalSize, merkleRoot, publisherKey }, held, at) {
    const known = seen.get(path);
    if (known?.root === merkleRoot) return known;
    const report = inspector.begin('site', { root: merkleRoot, name: path }, at);
    const object = { root: merkleRoot, report, blocks, here: new Set(held), isFollowed: false };
    seen.set(path, object);
    report('source', { source: KEPT, kind: 'kept', address: 'this browser' }, at);
    report('source', { source: SITE, kind: 'web', address: location.origin }, at);
    report('ready', {
      name: path, size: totalSize, signed: publisherKey ?? null, held, blocks: blocks.map(({ length }) => length),
      files: [{ path, offset: 0, length: totalSize }]
    }, at);
    for (const source of [KEPT, SITE]) report('connect', { source, others: 0, has: source === KEPT ? held.length : blocks.length }, at);
    return object;
  }

  function arrive(object, index, isKept, at) {
    const block = object?.blocks[index];
    if (!block) return;
    object.here.add(index);
    object.report('answer', { source: isKept ? KEPT : SITE, index, bytes: block.length, checking: 0, result: 'kept' }, at);
  }

  async function heldIn(store, blocks, carried = new Set()) {
    const found = await Promise.all(blocks.map(async ({ index, digestHex }) => carried.has(index) || Boolean(await store.match(`/blocks/${digestHex}`))));
    return blocks.filter((_, at) => found[at]).map(({ index }) => index);
  }

  /* What the worker tells, in its order. Of a film only some blocks are asked for, so what was here before is looked up. */
  async function take(entries, store) {
    for (const { path, at, object, part, index, kept, plain: isPlain } of entries) {
      const time = at - performance.timeOrigin;
      if (isPlain) {
        plain.add(path);
        continue;
      }
      if (!object) {
        arrive(seen.get(path), index, kept, time);
        continue;
      }
      const coming = new Set(entries.filter((entry) => entry.path === path).map((entry) => entry.index));
      const held = part ? (await heldIn(store, object.blocks)).filter((each) => !coming.has(each)) : [];
      tell(path, object, held, time).isFollowed = true;
    }
  }

  /** Asks the worker to tell. One that stopped has forgotten who asked, so this is done again and again. */
  function watch(store) {
    const worker = navigator.serviceWorker?.controller;
    if (!worker) return undefined;
    return new Promise((resolve) => {
      const { port1, port2 } = new MessageChannel();
      port1.onmessage = ({ data }) => {
        if (!Array.isArray(data)) return;
        turn = turn.then(() => take(data, store)).catch(() => {});
        void turn.then(resolve);
      };
      setTimeout(resolve, ANSWER_MS);
      /* An older worker reads this as a list of no pages to keep, and does nothing */
      worker.postMessage({ watch: true, soon: [] }, [port2]);
    });
  }

  /** What was kept since the last look came from the site. */
  async function lookAgain(store) {
    for (const object of seen.values()) {
      if (object.isFollowed || object.here.size === object.blocks.length) continue;
      for (const index of await heldIn(store, object.blocks)) if (!object.here.has(index)) arrive(object, index, false);
    }
  }

  async function lookAtPage(store, edition) {
    if (seen.has(location.pathname)) return;
    /* Sites published earlier keep their pages beside the blocks */
    const address = packOf(location.pathname);
    const pack = await edition?.match(address) ?? await store.match(address);
    if (!pack) return;
    const [first, second] = (await pack.text()).split('\n', 2);
    const object = JSON.parse(first);
    tell(location.pathname, object, await heldIn(store, object.blocks, new Set(JSON.parse(second))));
  }

  async function lookAtFiles(store) {
    const addresses = performance.getEntriesByType('resource').map(({ name }) => new URL(name)).filter(({ origin }) => origin === location.origin);
    for (const { pathname, search } of addresses.slice(0, MAX_FILES)) {
      if (seen.has(pathname)) continue;
      const described = await store.match(`/pages${pathname}.pudn${search}`);
      if (!described) continue;
      const object = await described.json();
      tell(pathname, object, await heldIn(store, object.blocks));
    }
  }

  /* The page and each file it asked for, by the address it is known under here; what carries objects is not counted. */
  function cover() {
    const files = new Map([[location.pathname, location.pathname]]);
    for (const { name } of performance.getEntriesByType('resource')) {
      const { protocol, origin, pathname } = new URL(name);
      if (!protocol.startsWith('http') || (origin === location.origin && /^\/(blocks|pages)\//.test(pathname))) continue;
      files.set(origin === location.origin ? pathname : origin + pathname, origin === location.origin ? pathname : null);
    }
    inspector.covers(files.size, [...files].filter(([, path]) => !seen.has(path) || plain.has(path)).map(([name]) => name).slice(0, MAX_FILES));
  }

  async function look(isAsked) {
    if (looking || !globalThis.caches) return;
    looking = true;
    try {
      const names = await caches.keys();
      const storeName = names.find((name) => name.startsWith('pudn-pages-'));
      if (!storeName) return;
      const editionName = names.find((name) => name.startsWith('pudn-edition-'));
      const store = await caches.open(storeName);
      await watch(store);
      if (!isAsked) return;
      await lookAgain(store);
      await lookAtPage(store, editionName && await caches.open(editionName));
      await lookAtFiles(store);
      cover();
    } catch {
      /* A site may keep something else under these names */
    } finally {
      looking = false;
    }
  }

  /* An older worker tells of a film alone, block by block while it plays. */
  navigator.serviceWorker?.addEventListener('message', ({ data }) => {
    const object = seen.get(data?.film);
    if (object && !object.isFollowed) arrive(object, data.index, data.kept);
  });

  void look(false);
  navigator.serviceWorker?.addEventListener('controllerchange', () => void look(false));

  /* The panel asks for a look by this event while it is open. */
  document.addEventListener('pudn-look', () => void look(true));
})();
