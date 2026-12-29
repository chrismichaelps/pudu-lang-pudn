/* Draws film/film.html frame by frame and writes template/public/film.mp4 and its still picture.
 * The results are committed, so a build of the site does not need this.
 *
 *   node film/draw.mjs             the film
 *   node film/draw.mjs 3 9.5 21    single moments, as film/moment-<seconds>.png
 *
 * Needs Chrome, ffmpeg, and magick. CHROME names another browser of its family. */
import { spawn } from "node:child_process";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

const RATE = 60;
const STILL = 37;
const PORT = 9491;
const here = fileURLToPath(new URL(".", import.meta.url));
const out = join(here, "../template/public");
const work = mkdtempSync(join(tmpdir(), "film-"));
const pause = (time) => new Promise((resolve) => setTimeout(resolve, time));
const ended = (child) => new Promise((resolve, reject) => child.on("exit", (code) => (code ? reject(new Error(`${child.spawnfile} ended with ${code}`)) : resolve())));

const browser = spawn(process.env.CHROME ?? "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", ["--headless=new", `--remote-debugging-port=${PORT}`, `--user-data-dir=${work}`, "--allow-file-access-from-files", "--hide-scrollbars", "--window-size=1920,1080", `file://${here}film.html`], { stdio: "ignore" });

async function connected() {
  for (let turn = 0; turn < 60; turn += 1) {
    await pause(250);
    const pages = await fetch(`http://127.0.0.1:${PORT}/json`).then((answer) => answer.json()).catch(() => []);
    const page = pages.find(({ type, url }) => type === "page" && url.endsWith("film.html"));
    if (page) return new WebSocket(page.webSocketDebuggerUrl);
  }
  throw new Error("the browser did not start");
}

try {
  const socket = await connected();
  await new Promise((resolve) => (socket.onopen = resolve));
  const waiting = new Map();
  let last = 0;
  socket.onmessage = ({ data }) => {
    const { id, result } = JSON.parse(data);
    const answered = waiting.get(id);
    if (typeof answered === "function") answered(result);
    waiting.delete(id);
  };
  const ask = (method, params = {}) => new Promise((resolve) => {
    waiting.set(++last, resolve);
    socket.send(JSON.stringify({ id: last, method, params }));
  });
  const run = async (expression) => {
    const { result, exceptionDetails } = await ask("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true });
    if (exceptionDetails) throw new Error(exceptionDetails.exception?.description ?? exceptionDetails.text);
    return result.value;
  };
  await ask("Emulation.setDeviceMetricsOverride", { width: 1920, height: 1080, deviceScaleFactor: 1, mobile: false });
  const picture = async (seconds) => {
    await run(`frame(${seconds})`);
    return Buffer.from((await ask("Page.captureScreenshot", { format: "png", optimizeForSpeed: true })).data, "base64");
  };

  const length = await run("ready");
  const moments = process.argv.slice(2).map(Number);
  if (moments.length > 0) {
    for (const moment of moments) writeFileSync(join(here, `moment-${moment}.png`), await picture(moment));
  } else {
    writeFileSync(join(work, "still.png"), await picture(STILL));
    await ended(spawn("magick", [join(work, "still.png"), "-strip", "-quality", "82", join(out, "film.webp")], { stdio: "inherit" }));
    /* A whole picture every second, so a reader who skips ahead needs little before it plays. */
    const encoder = spawn("ffmpeg", ["-y", "-loglevel", "error", "-f", "image2pipe", "-framerate", String(RATE), "-c:v", "png", "-i", "-", "-c:v", "libx264", "-preset", "veryslow", "-crf", "21", "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709", "-g", String(RATE), "-movflags", "+faststart", "-map_metadata", "-1", join(out, "film.mp4")], { stdio: ["pipe", "inherit", "inherit"] });
    const done = ended(encoder);
    for (let at = 0; at < length * RATE; at += 1) if (!encoder.stdin.write(await picture(at / RATE))) await new Promise((resolve) => encoder.stdin.once("drain", resolve));
    encoder.stdin.end();
    await done;
  }
} finally {
  browser.kill();
  await pause(500);
  rmSync(work, { recursive: true, force: true });
}
