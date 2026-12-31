// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { spawn } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { setFlagsFromString } from "node:v8";
import { runInNewContext } from "node:vm";
import { Disk } from "../disk.mjs";
import { emptyLibrary, FOLDER } from "../film.mjs";
import { until } from "../page.mjs";
import { confirmFrame, everythingIsWritten, frameIsSaved, openReview } from "../review.mjs";

const RUNNER = join(import.meta.dirname, "..", "run.mjs");
const PAGE_MAY_BE_SILENT_MS = 1000;

const NEVER_ENDS = `import { writeFileSync } from "node:fs";
export const checks = { async neverends(t) {
  const server = await t.server({ image: "" });
  writeFileSync(process.env.TOLD_IN + "/pid", String(server.pid));
  await new Promise(() => {});
} };`;
const WAITS_FOR_ITS_TWIN = `import { existsSync, writeFileSync } from "node:fs";
export const checks = { async twin(t) {
  const server = await t.server({ image: "" });
  writeFileSync(process.env.TOLD_IN + "/port" + process.env.TWIN, String(server.port));
  while (!existsSync(process.env.TOLD_IN + "/port" + (1 - process.env.TWIN))) await new Promise((later) => setTimeout(later, 5));
  if (!(await fetch(server.base + "/api/tasks")).ok) throw new Error("no answer");
} };`;

const FAILS_AFTER_ITS_ANSWER = `export const checks = { async answerstooearly() {
  setTimeout(() => Promise.reject(new Error("said too late")), 20);
} };`;
const HAS_NO_CHECKS = "export const checks = {};";
const OPENS_NO_PAGE = "export const checks = { async opensnopage() {} };";

function folderWithTheGroup(source) {
  const folder = mkdtempSync(join(tmpdir(), "group-"));
  writeFileSync(join(folder, "group.mjs"), source);
  return folder;
}
function isRunning(pid) {
  try {
    return !/^State:\s+Z/m.test(readFileSync("/proc/" + pid + "/status", "utf8"));
  } catch (error) {
    if (["ENOENT", "ESRCH"].includes(error.code)) return false;
    throw error;
  }
}
function runChecksIn(folder, more = {}) {
  const run = spawn(process.execPath, [RUNNER], { env: { ...process.env, CHECKS_DIR: folder, TOLD_IN: folder, MISTAKE: "", ...more } });
  let said = "";
  for (const output of [run.stdout, run.stderr]) output.on("data", (text) => (said += text));
  return new Promise((ended) => run.on("close", (code) => ended({ code, said })));
}

export const checks = {
  async unknowncall(t) {
    t.expectError(/not in the stand-in/);
    const page = await t.page();
    assert.throws(() => page.run("navigator.vibrate(1)"), /vibrate/);
    assert.throws(() => page.run('document.querySelector("p:has(b)")'), /p:has\(b\)/);
    assert.throws(() => page.run("document.body.animate([])"), /animate/);
    assert.throws(() => page.run("typeof showSaveFilePicker"), /showSaveFilePicker/);
    assert.equal(page.errors.length, 4);
  },

  async hangs() {
    const folder = folderWithTheGroup(NEVER_ENDS),
      pidFile = join(folder, "pid");
    let run;
    for (let limitMs = 300; !existsSync(pidFile); limitMs *= 4) run = await runChecksIn(folder, { CHECK_LIMIT_MS: limitMs });
    assert.equal(run.code, 1, run.said);
    assert.match(run.said, /RED {2}neverends/);
    assert.equal(isRunning(readFileSync(pidFile, "utf8")), false);
  },

  async sidebyside() {
    const folder = folderWithTheGroup(WAITS_FOR_ITS_TWIN),
      runs = await Promise.all([0, 1].map((twin) => runChecksIn(folder, { TWIN: twin }))),
      ports = [0, 1].map((twin) => readFileSync(join(folder, "port" + twin), "utf8"));
    assert.deepEqual(runs.map(({ code }) => code), [0, 0], runs.map(({ said }) => said).join("\n"));
    assert.notEqual(ports[0], ports[1]);
  },

  async silentpage(t) {
    const server = await t.server(),
      acknowledgesNothing = () => ({ send: (message) => !message.startsWith("ack ") }),
      page = await t.page({ server, disk: emptyLibrary(), onSocket: acknowledgesNothing }),
      task = async () => (await (await fetch(server.base + "/api/tasks")).json()).tasks[0];
    await page.until('$("holder").options.length > 1 && !$("scan").disabled', "the scan button");
    page.$("holder").value = "24x217";
    page.$("scan").click();
    await page.until(() => page.fetched.some((asked) => asked.startsWith("WS ack ")), "data of the strip");
    assert.equal((await task()).state, "running");
    const ended = await until(async () => {
      server.clock.advance(PAGE_MAY_BE_SILENT_MS + 1);
      const now = await task();
      return now.state !== "running" && now;
    }, "the server gives up");
    assert.equal(ended.state, "failed");
    assert.match(ended.reason, /this computer fell behind the scanner/);
  },

  async closedpageforgotten(t) {
    setFlagsFromString("--expose-gc");
    const collectGarbage = runInNewContext("gc"),
      page = await t.page(),
      world = new WeakRef(page.world);
    const reloaded = await page.reload();
    await until(() => (collectGarbage(), !world.deref()), "the closed page's world is given back");
    assert.ok(reloaded.world && !page.world);
  },

  async lateerror() {
    const run = await runChecksIn(folderWithTheGroup(FAILS_AFTER_ITS_ANSWER));
    assert.equal(run.code, 1, run.said);
    assert.match(run.said, /RED {2}answerstooearly[\s\S]*said too late[\s\S]*1 checks, 1 red/);
  },

  async nochecks() {
    const run = await runChecksIn(folderWithTheGroup(HAS_NO_CHECKS));
    assert.equal(run.code, 1, run.said);
    assert.match(run.said, /no checks in group\.mjs/);
  },

  async mistakenotloaded() {
    const folder = folderWithTheGroup(OPENS_NO_PAGE),
      mistake = join(folder, "mistake.json");
    writeFileSync(mistake, JSON.stringify({ file: "editor.js", from: "async function edRender() {", to: "async function edRender() { return;" }));
    const run = await runChecksIn(folder, { MISTAKE: mistake });
    assert.equal(run.code, 2, run.said);
    assert.match(run.said, /no page loaded the file with the mistake/);
  },

  async fileforms(t) {
    t.expectError(/not in the stand-in/);
    const disk = new Disk(),
      page = await t.page({ disk }),
      text = () => disk.text("log");
    disk.put("log", "first line\n");
    const folder = await page.world.showDirectoryPicker(),
      file = await folder.getFileHandle("log"),
      before = await file.getFile(),
      part = before.slice(0, 5);
    const write = async (options, ...steps) => {
      const writable = await file.createWritable(options);
      for (const [call, given] of steps) await writable[call](given);
      await writable.close();
    };
    await write({ keepExistingData: true }, ["write", { type: "write", position: 11, data: "second" }], ["write", new Blob([" line"])]);
    assert.equal(text(), "first line\nsecond line");
    await write({ keepExistingData: true }, ["truncate", 5], ["write", { type: "write", position: 6, data: "x" }]);
    assert.equal(text(), "first\0x");
    await write({ keepExistingData: true }, ["write", "F"]);
    assert.equal(text(), "First\0x");
    await write({ keepExistingData: true }, ["write", "ab"], ["truncate", 1], ["write", "Z"]);
    assert.equal(text(), "aZ");
    await write({ keepExistingData: true }, ["write", "ab"], ["write", { type: "write", data: "Y" }]);
    assert.equal(text(), "abY");
    await write(undefined, ["write", "new"]);
    assert.equal(text(), "new");
    for (const read of ["text", "arrayBuffer", "bytes"])
      for (const old of [before, part]) await assert.rejects(old[read](), { name: "NotReadableError" });
    await assert.rejects(Array.fromAsync(before.stream()), TypeError);
    assert.equal(Buffer.concat(await Array.fromAsync((await file.getFile()).stream())).toString(), "new");
    await assert.rejects(file.createWritable({ mode: "siloed" }), /createWritable option mode/);
    await assert.rejects(folder.removeEntry("log", { force: true }), /removeEntry option force/);
    const writable = await file.createWritable();
    await assert.rejects(writable.write({ type: "seek", position: 1 }), /write command seek/);
    await assert.rejects(writable.write(5), /write of 5/);
    assert.throws(() => writable.seek(1), /writable file\.seek/);
    disk.isFull = (path) => path === "log" || path === "localStorage";
    await assert.rejects(writable.write("more"), { name: "QuotaExceededError" });
    await assert.rejects(writable.close(), { name: "QuotaExceededError" });
    assert.equal(text(), "new");
    assert.throws(() => page.world.localStorage.setItem("a", "b"), { name: "QuotaExceededError" });
  },

  async scanlog(t) {
    const page = await openReview(t),
      { disk } = page,
      path = "scans/" + FOLDER + "/scan.log",
      logIsWritten = () => page.run("Promise.all([...scanLogs].map(scanLogWrite))"),
      topicsOf = async (bytes, n) => Object.keys((await page.run("ft")("logIndex", bytes)).frames[n] ?? {});
    await confirmFrame(page, 1);
    await frameIsSaved(page, 1);
    await everythingIsWritten(page);
    await logIsWritten();
    const first = disk.bytes(path).slice();
    assert.ok((await topicsOf(first.slice(), 1)).includes("file.closed"));
    assert.deepEqual((await topicsOf(first.slice(), 2)).filter((topic) => topic.startsWith("file.")), []);
    await confirmFrame(page, 2);
    await frameIsSaved(page, 2);
    await everythingIsWritten(page);
    await logIsWritten();
    const second = disk.bytes(path);
    assert.deepEqual(Buffer.from(second.subarray(0, first.length)), Buffer.from(first));
    for (const n of [1, 2]) assert.ok((await topicsOf(second.slice(), n)).includes("file.closed"));
    assert.ok(!Buffer.from(second).includes("log.write_failed"));
  },
};
