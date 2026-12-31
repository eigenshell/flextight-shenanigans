// SPDX-License-Identifier: GPL-2.0-or-later
import { readdirSync, readFileSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { Disk } from "./disk.mjs";
import { openPage, until } from "./page.mjs";
import { ROOT, startServer } from "./server.mjs";

const HOLDERS = join(ROOT, "holders");
const PREVIEW_JOB = join(ROOT, "tests", "fixtures", "ftwebd", "preview.job");
const STRIP = { columns: 666, lines: 4797, channels: 3 };
const DARK_LEVEL = 300;
const CLEAR_LEVEL = 5000;
const ORANGE_MASK_DENSITIES = [0.21, 0.4, 0.6];
const DENSE = 1.2;
const THIN = 0.3;
const HOLDER = "24x217";
const SMALL_WINDOWS_PPI = 525;
const RECORD_END = 5;
const RECORD_INDEX_AT = 1;
const PREVIEW_WITHIN_MS = 15000;
const LIBRARY_JSON = '{"format": "flextight-library", "schema": 1}\n';

export const FOLDER = "2026-12-01_001";
export const SCAN_ID = FOLDER + ".preview1";
export const RECORD = "scans/" + FOLDER + "/preview1.json";
export const SPOOLS = "opfs/strips/" + SCAN_ID + "/";

async function framesOfThePreviewJob() {
  const page = await openPage(),
    ft = page.run("ft"),
    holders = Object.fromEntries(readdirSync(HOLDERS).filter((file) => file.endsWith(".json"))
      .map((file) => [file.slice(0, -".json".length), JSON.parse(readFileSync(join(HOLDERS, file), "utf8"))])),
    header = "px=" + STRIP.columns + "\nx=2\nbin=12\n";
  await ft("holdersLoad", JSON.stringify(holders));
  await ft("job", readFileSync(PREVIEW_JOB, "utf8"));
  const { frames } = await ft("jobJson", header);
  page.close();
  return frames.map(({ x, y, w, h }) => ({ top: Math.trunc(x), bottom: Math.trunc(x + w), left: Math.trunc(y), right: Math.trunc(y + h) }));
}
function drawStrip(frames) {
  const samples = new Uint16Array(STRIP.lines * STRIP.columns * STRIP.channels),
    levelsOf = (density) =>
      ORANGE_MASK_DENSITIES.map((mask) => Math.round(DARK_LEVEL + 10 ** -(mask + density) * (CLEAR_LEVEL - DARK_LEVEL))),
    fill = (top, bottom, left, right, density) => {
      const levels = levelsOf(density);
      for (let line = top; line < bottom; line++)
        for (let column = left; column < right; column++) samples.set(levels, (line * STRIP.columns + column) * STRIP.channels);
    };
  fill(0, STRIP.lines, 0, STRIP.columns, 0);
  for (const { top, bottom, left, right } of frames) {
    const middle = (top + bottom) >> 1;
    fill(top, middle, left, right, DENSE);
    fill(middle, bottom, left, right, THIN);
  }
  return new Uint8Array(samples.buffer);
}
let stripImage = null;
export const filmStrip = () =>
  (stripImage ??= framesOfThePreviewJob().then((frames) => {
    const file = join(tmpdir(), "strip-" + process.pid + ".raw");
    writeFileSync(file, drawStrip(frames));
    return file;
  }));

export function emptyLibrary() {
  const disk = new Disk();
  disk.put("library.json", LIBRARY_JSON);
  disk.put("scans/");
  disk.isLibraryRemembered = true;
  return disk;
}

async function previewByThePage() {
  const server = await startServer({ image: await filmStrip() }),
    page = await openPage({ server, disk: emptyLibrary() });
  try {
    page.world.today = () => FOLDER.slice(0, FOLDER.indexOf("_"));
    await page.until('$("holder").options.length > 1 && !$("scan").disabled', "the scan button");
    page.$("holder").value = HOLDER;
    page.$("scan").click();
    await page.until("!pvOpen() && scanHasPageJob && frames.length === 6 && drawnFrameMarks.length === 6 && !calls.size && !workUnderWay.size",
      "the first preview", PREVIEW_WITHIN_MS);
    await page.run("scanFlush()");
    await page.run("Promise.all([...scanWriteQueues.values()])");
  } finally {
    page.close();
    await server.stop();
  }
  const disk = page.disk.copy();
  Object.assign(disk, { local: {}, session: {} });
  disk.privateStorage.children.clear();
  return disk;
}
let previewed = null;
const previewedOnce = () => (previewed ??= previewByThePage());

function receiveAllOf(server, token, taskId) {
  const socket = new WebSocket(server.base.replace("http", "ws") + "/api/data"),
    received = [];
  socket.binaryType = "arraybuffer";
  return new Promise((done, failed) => {
    let next = 0,
      isAckDue = false;
    const acknowledge = () => {
      isAckDue = false;
      if (socket.readyState !== WebSocket.OPEN) return;
      socket.send("ack " + taskId + " " + next);
      const isWhole = received.at(-1)[0] === RECORD_END;
      if (isWhole) socket.close(1000);
    };
    socket.onopen = () => {
      socket.send("hello " + token);
      socket.send("open " + taskId + " 0");
    };
    socket.onmessage = ({ data }) => {
      received.push(new Uint8Array(data));
      next = new DataView(data).getUint32(RECORD_INDEX_AT, true) + 1;
      if (!isAckDue) setImmediate(acknowledge);
      isAckDue = true;
    };
    socket.onerror = failed;
    socket.onclose = () => done(new Uint8Array(Buffer.concat(received)));
  });
}
async function previewOnTheServer(server) {
  const ask = async (path, method, headers = {}, body = undefined) => {
    const response = await fetch(server.base + path, { method, headers, body: body && JSON.stringify(body) });
    if (!response.ok) throw new Error(method + " " + path + ": " + response.status);
    return response;
  };
  const { token } = await (await ask("/api/session", "POST")).json(),
    headers = { "X-Scanner-Token": token },
    task = { strip: SCAN_ID, kind: "preview", name: "strip", then: "wait", holder: HOLDER },
    { id } = await (await ask("/api/tasks", "POST", headers, task)).json(),
    data = await receiveAllOf(server, token, id),
    { boot } = await until(async () => {
      const queue = await (await ask("/api/tasks", "GET")).json();
      return queue.tasks[0].state === "done" && queue;
    }, "the server's preview");
  await ask("/api/session", "DELETE", headers);
  return { file: "strip@" + boot + "." + id + ".rec", data };
}

export async function landed({ frames = {}, scan = {}, ...serverOptions } = {}) {
  const disk = (await previewedOnce()).copy(),
    server = await startServer({ image: await filmStrip(), ...serverOptions });
  try {
    const { file, data } = await previewOnTheServer(server),
      record = { ...disk.json(RECORD), ppi: SMALL_WINDOWS_PPI, ...scan };
    record.frames = record.frames.map((frame) => ({ ...frame, ppi: SMALL_WINDOWS_PPI, ...frames[frame.n] }));
    disk.put(RECORD, record);
    disk.put(SPOOLS + file, data);
  } catch (error) {
    await server.stop();
    throw error;
  }
  return { server, disk };
}
