// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// The program that opens pages from this device, in a real browser.
import assert from "node:assert/strict";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, before, test } from "node:test";
import { fileURLToPath } from "node:url";
import { browse, sleep } from "./browser.mjs";
import { serve } from "./server.mjs";

const SITE = fileURLToPath(new URL("../../_site", import.meta.url));
let folder, site, page;

const until = async (expression, why) => {
  for (const end = Date.now() + 8000; Date.now() < end; await sleep(50)) if (await page.run(expression)) return;
  assert.fail(`${why}: ${await page.run("location.href + ' ' + document.title")}`);
};
const open = async (path) => {
  await page.ask("Page.navigate", { url: site.origin + path });
  await until(`location.pathname === ${JSON.stringify(path)} && document.readyState === "complete" && !!document.querySelector(".object")`, `${path} opens`);
};
const asked = async (work) => {
  const from = site.tally.paths.length;
  await work();
  return site.tally.paths.slice(from).filter((path) => path !== "/pages.js");
};
const kept = (path) => `caches.match("${path}").then(Boolean)`;

before(async () => {
  folder = mkdtempSync(join(tmpdir(), "pudn-speed-"));
  site = await serve(SITE, folder, { wait: 0, objects: true });
  page = await browse(folder, site.trust);
  await open("/learn/c");
  await until(kept("/pages/learn/c.pack"), "the first page is taken in");
  await until("!!navigator.serviceWorker.controller", "the program runs");
});
after(async () => {
  await page?.close();
  site?.close();
  rmSync(folder, { recursive: true, force: true, maxRetries: 20, retryDelay: 100 });
});

test("a kept page opens without a request", async () => {
  await open("/learn/links");
  await until(kept("/pages/learn/links.pack"), "the page is kept");
  await sleep(800);
  const own = (path) => path.includes("/learn/c") || path.includes("/assets/"); /* Others are pages kept ahead */
  assert.deepEqual((await asked(() => open("/learn/c"))).filter(own), []);
  await until(`document.querySelector(".object").textContent.includes("already on this device")`, "the footer tells of it");
});

test("a damaged copy is noticed and fetched again", async () => {
  const text = "document.querySelector('main').textContent";
  const sound = await page.run(text);
  await page.run(`(async () => { for (const name of await caches.keys()) { const held = await caches.open(name); const found = await held.match("/pages/learn/c.pack");
    if (!found) continue; const bytes = new Uint8Array(await found.arrayBuffer()); bytes[bytes.length - 40] ^= 1; await held.put("/pages/learn/c.pack", new Response(bytes, { headers: found.headers })); } })()`);
  assert.ok((await asked(() => open("/learn/c"))).includes("/pages/learn/c.pack"));
  assert.equal(await page.run(text), sound);
});

test("a kept page opens while the server is away, and so does its style", async () => {
  await sleep(300);
  site.tally.away = true;
  await open("/learn/links");
  assert.ok(await page.run("getComputedStyle(document.body).margin === '0px' && document.styleSheets.length > 0"));
  site.tally.away = false;
});

test("an address that names another site is never followed", async () => {
  await page.run(`navigator.serviceWorker.controller.postMessage({ soon: ["//localhost:9/x", "https://localhost:9/x", 7, null] })`);
  await sleep(300);
  assert.equal(await page.run("caches.keys().then((names) => Promise.all(names.map((name) => caches.open(name).then((held) => held.keys())))).then((all) => all.flat().filter(({ url }) => !url.startsWith(location.origin)).length)"), 0);
  await page.ask("Page.navigate", { url: `${site.origin}//localhost:9/x` });
  await sleep(500);
  assert.equal(await page.run("location.origin"), site.origin);
  await open("/learn/c");
});

test("a new edition is told of, and replaces the pages of the old one", async () => {
  await sleep(300);
  site.publish("later", [["/pages/learn/c.pack", "/pages/learn/links.pack"]]);
  await open("/learn/c");
  await until(`document.querySelector(".object").textContent.includes("has changed")`, "the reader is told");
  await until("caches.keys().then((names) => names.filter((name) => name.includes('edition')).join() === 'pudn-edition-later')", "the old pages are gone");
  await page.run("document.querySelector('.object span a').click()");
  await until("document.title.startsWith('Links')", "the new page opens");
});

test("the program tells developer tools of each block, also of those before they asked", async () => {
  const told = async (path, count) => {
    await page.run(`(() => {
      const { port1, port2 } = new MessageChannel();
      window.told ??= [];
      port1.onmessage = ({ data }) => told.push(...data);
      navigator.serviceWorker.controller.postMessage({ watch: true, soon: [] }, [port2]);
    })()`);
    const own = `told.filter((entry) => entry.path === "${path}")`;
    await until(`${own}.length >= ${count}`, `${path} is told of`);
    return page.run(`${own}.map(({ object, at, ...entry }) => ({ ...entry, after: at - performance.timeOrigin, count: object?.blocks.length }))`);
  };
  await open("/learn/links");
  await until(kept("/pages/learn/links.pack"), "the page is kept");
  await open("/learn/c");
  await open("/learn/links");
  const [first, ...blocks] = await told("/learn/links", 3);
  assert.equal(first.count, blocks.length, "a description comes first, and then every block once");
  assert.ok(blocks.every(({ kept }) => kept));
  assert.ok([first, ...blocks].every(({ after }) => after >= 0), "the times are those of the page");
  await page.run('void fetch("/public/film.mp4", { headers: { Range: "bytes=65536-196607" } }).then((answer) => answer.arrayBuffer())');
  const film = await told("/public/film.mp4", 3);
  const [part, ...pieces] = film.map(({ part, index, kept }) => part ?? [index, kept]);
  assert.deepEqual([part, ...pieces.sort(([one], [other]) => one - other)], [true, [1, false], [2, false]], "its blocks are asked for side by side, and end in any order");
});

/* Each file the open page asked for, and whether this device has its descriptor and every block of it. */
const FILES = `(async () => {
  const store = await caches.open("pudn-pages-2");
  const paths = [...new Set(performance.getEntriesByType("resource").map(({ name }) => new URL(name)).filter(({ pathname }) => !/^\\/(blocks|pages)\\//.test(pathname)).map(({ pathname, search }) => pathname + search))];
  return Promise.all(paths.map(async (path) => {
    const [name, search = ""] = path.split("?");
    const description = await store.match("/pages" + name + ".pudn" + (search && "?" + search));
    if (!description) return [name, false];
    const { blocks } = await description.json();
    return [name, (await Promise.all(blocks.map(({ digestHex }) => store.match("/blocks/" + digestHex)))).every(Boolean)];
  }));
})()`;

test("every file of a page is an object, on a first visit and on later ones", async () => {
  await page.run(`(async () => { for (const held of await navigator.serviceWorker.getRegistrations()) await held.unregister(); for (const name of await caches.keys()) await caches.delete(name); })()`);
  await open("/learn/c");
  assert.equal(await page.run("performance.getEntriesByType('navigation')[0].workerStart"), 0, "the first page came before the program");
  const whole = `${FILES}.then((files) => files.some(([name]) => name === "/site.webmanifest") && files.every(([, isHere]) => isHere))`; /* The manifest comes last, and at no fixed time */
  await until(whole, "the first files are taken in").catch(async () => assert.fail(JSON.stringify(await page.run(FILES))));
  await open("/learn/links");
  await until(whole, "the later files are objects").catch(async () => assert.fail(JSON.stringify(await page.run(FILES))));
  for (const [path, type] of [["/links.json", "application/speculationrules+json"], ["/icon.svg", "image/svg+xml"], ["/robots.txt", "text/plain"]]) {
    const [status, found, kept] = await page.run(`fetch("${path}").then(async (answer) => [answer.status, answer.headers.get("Content-Type"), Boolean(await caches.match("/pages${path}.pudn"))])`);
    assert.deepEqual([status, found.startsWith(type), kept], [200, true, true], path);
  }
});

test("a file that is no object is served all the same, and told of", async () => {
  await page.run(`(() => { const { port1, port2 } = new MessageChannel(); window.told = []; port1.onmessage = ({ data }) => told.push(...data);
    navigator.serviceWorker.controller.postMessage({ watch: true, soon: [] }, [port2]); return fetch("/none.json").then(({ status }) => (window.answered = status)); })()`);
  await until(`answered === 404 && told.some(({ path, plain }) => path === "/none.json" && plain)`, "the tools hear of it");
});
