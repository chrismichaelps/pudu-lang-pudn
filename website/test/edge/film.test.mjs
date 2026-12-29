// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
import assert from "node:assert/strict";
import { registerHooks } from "node:module";
import { test } from "node:test";

// The compiled page program exists only after a build. No film needs it, so an empty page stands in.
const STAND_IN = 'export default null; export const SLOT = "<slot>"; export const render = () => ({ status: 404, markup: "" });';
registerHooks({
  resolve: (name, context, next) => (/\/\.build\/|\/program\.mjs$/.test(name) ? { url: `empty:${name}`, shortCircuit: true } : next(name, context)),
  load: (url, context, next) => (url.startsWith("empty:") ? { format: "module", source: STAND_IN, shortCircuit: true } : next(url, context)),
});
const { default: worker } = await import("../../edge/worker.mjs");

const FILM = Uint8Array.from({ length: 100 }, (_, at) => at);

/** Published files as the host serves them: it reads escaped letters, and a film is there under any spelling. */
function published() {
  const asked = [];
  const fetch = async (address) => {
    const path = decodeURIComponent(new URL(address).pathname);
    asked.push(path);
    return path === "/public/film.mp4" ? new Response(FILM, { headers: { ETag: '"one"' } }) : new Response("<slot>");
  };
  return { asked, env: { ASSETS: { fetch } } };
}
const ask = (env, path, headers = {}) => worker.fetch(new Request(`https://site.test${path}`, { headers }), env);

test("a film answers for the part asked, and is read from the host once", async () => {
  const { asked, env } = published();
  const part = await ask(env, "/public/film.mp4", { Range: "bytes=10-19" });
  assert.equal(part.status, 206);
  assert.equal(part.headers.get("Content-Range"), "bytes 10-19/100");
  assert.deepEqual(new Uint8Array(await part.arrayBuffer()), FILM.slice(10, 20));
  assert.equal((await ask(env, "/public/film.mp4", { Range: "bytes=100-" })).status, 416);
  assert.equal((await ask(env, "/public/film.mp4")).status, 200);
  assert.deepEqual(asked, ["/public/film.mp4"]);
});

test("another spelling of a film's name is not a second film to keep", async () => {
  const { asked, env } = published();
  for (const path of ["/public/fil%6D.mp4", "/public/%66ilm.mp4", "/public/film%2Emp4"]) {
    const answer = await ask(env, path, { Range: "bytes=0-9" });
    assert.equal(answer.status, 404, path);
  }
  assert.ok(!asked.includes("/public/film.mp4"));
});
