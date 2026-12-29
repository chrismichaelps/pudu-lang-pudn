// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Chris M. Perez Santiago
// A real browser driven over its debugging connection.
import { spawn } from "node:child_process";
import { existsSync } from "node:fs";
import { join } from "node:path";

const chrome = [process.env.PUDN_BROWSER, "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", "/usr/bin/google-chrome", "/usr/bin/chromium"].find((path) => path && existsSync(path));
export const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export async function browse(folder, trust) {
  const flags = ["--headless=new", "--remote-debugging-port=0", `--ignore-certificate-errors-spki-list=${trust}`, "--window-size=1280,860", "--no-first-run", "--mute-audio", `--user-data-dir=${join(folder, "profile")}`, "about:blank"];
  const [command, args] = process.platform === "darwin" ? ["/usr/bin/arch", ["-arm64", "-x86_64", chrome, ...flags]] : [chrome, process.env.CI ? ["--no-sandbox", ...flags] : flags];
  const child = spawn(command, args, { stdio: ["ignore", "ignore", "pipe"] });
  const port = await new Promise((resolve) => {
    let text = "";
    child.stderr.on("data", (part) => {
      text += part;
      const found = text.match(/127\.0\.0\.1:(\d+)\/devtools/);
      if (found) resolve(found[1]);
    });
  });
  const { webSocketDebuggerUrl } = await (await fetch(`http://127.0.0.1:${port}/json/new?about:blank`, { method: "PUT" })).json();
  const socket = new WebSocket(webSocketDebuggerUrl);
  await new Promise((resolve) => (socket.onopen = resolve));
  const waiting = new Map();
  let last = 0;
  socket.onmessage = ({ data }) => {
    const { id, result } = JSON.parse(data);
    const answered = waiting.get(id);
    waiting.delete(id);
    if (typeof answered === "function") answered(result);
  };
  const ask = (method, params = {}) => new Promise((resolve) => {
    waiting.set(++last, resolve);
    socket.send(JSON.stringify({ id: last, method, params }));
  });
  /* A page that is left takes its unfinished answer with it, so nothing is waited for long. */
  const run = async (expression) => (await Promise.race([ask("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true }), sleep(1000)]))?.result?.value;
  return { ask, run, close: async () => {
    const gone = new Promise((resolve) => child.once("exit", resolve));
    await Promise.race([ask("Browser.close"), sleep(2000)]);
    await gone;
  } };
}
