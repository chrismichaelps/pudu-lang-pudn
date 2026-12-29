// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// Times how soon pages appear in a real browser, in the ordinary way and as objects.
//   node website/test/speed/run.mjs [milliseconds each answer waits, 100]
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { browse, sleep } from "./browser.mjs";
import { serve } from "./server.mjs";

const SITE = fileURLToPath(new URL("../../_site", import.meta.url));
const PAGES = ["/learn/c", "/learn/links", "/learn/javascript", "/learn/security", "/learn/command-line", "/learn/how-it-works", "/learn/limitations", "/learn/run-a-relay"];
const wait = Number(process.argv[2] ?? 100);

const SHOWN = `(() => {
  const [paint] = performance.getEntriesByName("first-contentful-paint");
  const [at] = performance.getEntriesByType("navigation");
  return { paint: paint?.startTime, start: at?.responseStart, done: at?.domContentLoadedEventEnd, loaded: at?.loadEventEnd, path: location.pathname };
})()`;

const middle = (values) => [...values].sort((a, b) => a - b)[values.length >> 1];

async function measure(objects) {
  const folder = mkdtempSync(join(tmpdir(), "pudn-speed-"));
  const site = await serve(SITE, folder, { wait, objects });
  const page = await browse(folder, site.trust);
  try {
    const visit = async (path) => {
      await page.ask("Page.navigate", { url: site.origin + path });
      let told;
      for (const end = Date.now() + 15000; Date.now() < end; await sleep(20)) {
        told = await page.run(SHOWN);
        if (told?.path === path && told.paint && told.loaded) return told;
      }
      throw new Error(`${path} did not appear: ${JSON.stringify(told)}`);
    };
    await visit("/learn/");
    await sleep(1500 + wait * 15);
    const rounds = [];
    for (const name of ["first visit", "second visit"]) {
      const before = { ...site.tally };
      const seen = [];
      for (const path of PAGES) { seen.push(await visit(path)); await sleep(250 + wait * 2); }
      rounds.push({ way: objects ? "objects" : "ordinary", name, start: Math.round(middle(seen.map(({ start }) => start))), paint: Math.round(middle(seen.map(({ paint }) => paint))),
        done: Math.round(middle(seen.map(({ done }) => done))), requests: site.tally.requests - before.requests, kilobytes: Math.round((site.tally.bytes - before.bytes) / 1024) });
    }
    return rounds;
  } finally {
    await page.close();
    site.close();
    rmSync(folder, { recursive: true, force: true, maxRetries: 20, retryDelay: 100 });
  }
}

console.log(`Each answer waits ${wait} ms. Medians over ${PAGES.length} pages, in milliseconds.`);
console.table([...(await measure(false)), ...(await measure(true))]);
process.exit(0);
