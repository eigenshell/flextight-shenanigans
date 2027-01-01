// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { FOLDER, FRAMES, RECORD, SPOOLS } from "../film.mjs";
import { until } from "../page.mjs";
import { addSecondScan, confirmFrame, everythingIsWritten, frameInTheRecord, frameIsSaved, hold, NOTE_OF_FRAME_ONE, openEditor,
  openReview, pressRescan, theReviewIsAtRest } from "../review.mjs";

const SECOND = "2026-12-02_001";
const SECOND_ID = SECOND + ".preview1";
const SECOND_RECORD = RECORD.replace(FOLDER, SECOND);
const ACKNOWLEDGED_BEFORE_THE_RELOAD = 3;
const LONGEST_PAUSE_BEFORE_A_SECOND_TRY_MS = 2000;

const tasksOf = async (server) => (await (await fetch(server.base + "/api/tasks")).json()).tasks;
function assertTheDngIsWhole(disk, n) {
  const { raw } = frameInTheRecord(disk, n),
    bytes = disk.bytes("scans/" + FOLDER + "/" + raw.file);
  assert.equal(bytes.length, raw.bytes);
  assert.equal(createHash("sha256").update(bytes).digest("hex"), raw.sha256);
}
async function editorOnAFrameWithDust(t) {
  const film = await t.landed({ frames: { 1: { dust: true } } }),
    page = await openReview(t, { film });
  await confirmFrame(page, 1);
  await frameIsSaved(page, 1);
  await everythingIsWritten(page);
  await openEditor(page, 1);
  await everythingIsWritten(page);
  const { edSay } = page.world;
  page.saysInTheEditor = [];
  page.world.edSay = (text, ...rest) => {
    page.saysInTheEditor.push(text);
    return edSay(text, ...rest);
  };
  return { page, disk: film.disk };
}
async function assertDevelopedWithoutDust(page, disk) {
  const answers = () => page.saysInTheEditor.filter((text) => /^developed|^not /.test(text));
  await page.until(() => answers().length && !page.$("ed-render").disabled, "an answer to Develop");
  assert.deepEqual(answers(), ["developed"]);
  const { dust, out } = frameInTheRecord(disk, 1);
  assert.equal(dust, false);
  assert.ok(disk.bytes("scans/" + FOLDER + "/" + out.file).length);
}

async function theSecondScanStaysAsItWas(t, { isHeld, press }) {
  const film = await t.landed(),
    { disk, server } = film;
  addSecondScan(disk, SECOND);
  const page = await openReview(t, { film }),
    { held, letGo } = hold(),
    before = disk.text(SECOND_RECORD);
  let isAnyHeld = false;
  page.onOp = (op, args) => {
    if (isAnyHeld || !isHeld(op, args)) return null;
    isAnyHeld = true;
    return held;
  };
  press(page);
  await page.until(() => isAnyHeld, "the press waits for the engine");
  page.run("lastQ.is_park_failed = true");
  page.go("s=" + SECOND);
  await page.until('openScanId === "' + SECOND_ID + '" && frames.length === ' + FRAMES + ' && pvImg && calls.size === 1', "only the held call left");
  await page.noMoreWork();
  letGo();
  await theReviewIsAtRest(page, SECOND_ID);
  await page.noMoreWork();
  await everythingIsWritten(page);
  assert.ok(disk.text(SECOND_RECORD) === before, "the second scan's record changed");
  assert.deepEqual(page.posted, page.posted.filter(({ strip }) => strip !== SECOND_ID));
  assert.deepEqual((await tasksOf(server)).filter(({ strip }) => strip === SECOND_ID), []);
  page.close();
}
async function theSecondScanStaysAsItWasAfterEach(t, presses) {
  for (const [name, pressed] of Object.entries(presses))
    await theSecondScanStaysAsItWas(t, pressed).catch((error) => {
      throw new Error(name + ": " + error.message, { cause: error });
    });
}
const asksForTheTable = (op, [call]) => op === "queue" && call === "table";
const CROPPED = "{ x: 60, y: 60, w: 300, h: 200 }";
const EDITS = {
  cropBefore: { isHeld: (op) => op === "frameLabels", press: (page) => page.run("void crop(frame(1), " + CROPPED + ")") },
  cropAfter: { isHeld: (op) => op === "frameBox", press: (page) => page.run("void crop(frame(1), " + CROPPED + ")") },
  merge: { isHeld: (op) => op === "frameLabels", press: (page) => page.$("mg").click() },
  plan: { isHeld: (op) => op === "planFrames", press: (page) => page.run("void crop(frame(1), " + CROPPED + ")") },
};
const PRESSES = {
  confirm: {
    isHeld: asksForTheTable,
    press(page) {
      for (let times = 0; times < 3; times++) page.$("ok").click();
    },
  },
  resolution: {
    isHeld: asksForTheTable,
    press(page) {
      page.$("ok").click();
      setImmediate(() => {
        page.$("fppi").value = "1730";
        page.$("fppi").onchange();
      });
    },
  },
  name: {
    isHeld: (op, [call]) => op === "printRules" && call === "name",
    press(page) {
      page.$("name").value = "lake";
      page.$("name").onchange();
    },
  },
};

export const checks = {
  async pressedthenleft(t) {
    await theSecondScanStaysAsItWasAfterEach(t, PRESSES);
  },

  async editedthenleft(t) {
    await theSecondScanStaysAsItWasAfterEach(t, EDITS);
  },

  async leftwithaquestion(t) {
    const film = await t.landed(),
      { disk } = film;
    addSecondScan(disk, SECOND);
    const page = await openReview(t, { film }),
      before = disk.text(SECOND_RECORD);
    await confirmFrame(page, 1);
    await frameIsSaved(page, 1);
    page.run("void crop(frame(1), " + CROPPED + ")");
    await page.until('$("dlg").open', "the question");
    page.go("s=" + SECOND);
    await theReviewIsAtRest(page, SECOND_ID);
    assert.ok(!page.$("dlg").open, "the first scan's question is asked in the second");
    await page.noMoreWork();
    await everythingIsWritten(page);
    assert.ok(disk.text(SECOND_RECORD) === before, "the second scan's record changed");
  },

  async tasksunread(t) {
    let acknowledged = 0,
      isListReadable = true,
      isStreamUp = false;
    const film = await t.landed(),
      { disk, server } = film,
      leftover = SPOOLS + "w06_h0000000a@7.7.rec",
      stopsAcknowledging = () => ({ send: (message) => !message.startsWith("ack ") || acknowledged++ < ACKNOWLEDGED_BEFORE_THE_RELOAD }),
      page = await openReview(t, { film, onSocket: stopsAcknowledging }),
      spoolOfTheWindow = () => disk.ls(SPOOLS).find((path) => path.startsWith(SPOOLS + "w01_"));
    page.$("ok").click();
    await page.until(() => acknowledged > ACKNOWLEDGED_BEFORE_THE_RELOAD && spoolOfTheWindow(), "half a window");
    assert.deepEqual((await tasksOf(server)).filter(({ kind }) => kind === "scan").map(({ state }) => state), ["running"]);
    const spool = spoolOfTheWindow();
    disk.put(leftover);
    isListReadable = false;
    const isAskedForTheList = (path, { method = "GET" }) => path === "/api/tasks" && method === "GET",
      reloaded = await page.reload({ onSocket: null, onEvents: () => isStreamUp,
        onFetch: (path, options) => !isListReadable && isAskedForTheList(path, options) ? new Response("{}", { status: 503 }) : null });
    await reloaded.until("stripWhoseReviewHandlesItsQueue === cur && frames.length === " + FRAMES + " && sel", "the review without the list");
    await reloaded.noMoreWork();
    assert.ok(disk.ls(SPOOLS).includes(spool), "the running window's copy is gone: " + disk.ls(SPOOLS));
    isListReadable = true;
    reloaded.advance(LONGEST_PAUSE_BEFORE_A_SECOND_TRY_MS);
    await until(() => !disk.ls(SPOOLS).includes(leftover), "the leftover of another run is swept");
    isStreamUp = true;
    reloaded.advance(LONGEST_PAUSE_BEFORE_A_SECOND_TRY_MS);
    await frameIsSaved(reloaded, 1);
    await everythingIsWritten(reloaded);
    assertTheDngIsWhole(disk, 1);
  },

  async sweptwhilewriting(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    await confirmFrame(page, 1);
    await frameIsSaved(page, 1);
    await everythingIsWritten(page);
    let acknowledged = 0,
      isListReadable = false,
      isDngClosing = false;
    page.onSocket = () => ({ send: (message) => !message.startsWith("ack ") || acknowledged++ < ACKNOWLEDGED_BEFORE_THE_RELOAD });
    pressRescan(page);
    await page.until(() => acknowledged > ACKNOWLEDGED_BEFORE_THE_RELOAD, "half a rescan");
    delete disk.local[NOTE_OF_FRAME_ONE];
    const { held, letGo } = hold();
    disk.before = async (what, path) => {
      if (what !== "close" || !path.endsWith(".dng")) return;
      isDngClosing = true;
      await held;
    };
    const reloaded = await page.reload({ onSocket: null, onFetch: (path, { method = "GET" }) =>
      !isListReadable && path === "/api/tasks" && method === "GET" ? new Response("{}", { status: 503 }) : null });
    await reloaded.until(() => isDngClosing, "the rescan's DNG closes");
    const spool = disk.ls(SPOOLS).find((path) => path.startsWith(SPOOLS + "w01_"));
    assert.ok(spool);
    isListReadable = true;
    reloaded.advance(LONGEST_PAUSE_BEFORE_A_SECOND_TRY_MS);
    await reloaded.until("!waitForTheTaskList", "the list is read");
    await reloaded.noMoreWork();
    assert.ok(disk.ls(SPOOLS).includes(spool), "the copy of the window being saved is gone: " + disk.ls(SPOOLS));
    letGo();
    await frameIsSaved(reloaded, 1);
    await everythingIsWritten(reloaded);
    assertTheDngIsWhole(disk, 1);
  },

  async dustthendevelop(t) {
    const { page, disk } = await editorOnAFrameWithDust(t),
      { held: untilDevelopIsPressed, letGo: developIsPressed } = hold(),
      { held: untilDevelopReads, letGo: developReads } = hold(),
      { held: untilTheSaveIsOver, letGo: saveIsOver } = hold();
    let isSaveUnderWay = false,
      isSaved = false;
    disk.before = async (what, path) => {
      if (path !== RECORD || isSaved) return;
      if (what === "close") {
        isSaveUnderWay = true;
        await untilDevelopIsPressed;
        await Promise.race([untilDevelopReads, page.noMoreWork()]);
        isSaved = true;
        setImmediate(saveIsOver);
      } else if (what === "content" && isSaveUnderWay) {
        developReads();
        await untilTheSaveIsOver;
      }
    };
    page.$("ed-dust").click();
    await page.until(() => isSaveUnderWay, "the save under way");
    page.$("ed-render").click();
    developIsPressed();
    await assertDevelopedWithoutDust(page, disk);
  },

  async changedwhilesaving(t) {
    const { page, disk } = await editorOnAFrameWithDust(t),
      { held: untilDevelopIsPressed, letGo: developIsPressed } = hold(),
      { held: untilTheSecondSaveReads, letGo: secondSaveReads } = hold(),
      { held: untilTheFirstSaveIsOver, letGo: firstSaveIsOver } = hold();
    let reads = 0,
      isFirstReadOver = false;
    disk.before = async (what, path) => {
      if (path !== RECORD) return;
      if (what === "close") setImmediate(firstSaveIsOver);
      if (what !== "content") return;
      reads++;
      if (reads === 1) {
        await untilDevelopIsPressed;
        await Promise.race([untilTheSecondSaveReads, page.noMoreWork()]);
        isFirstReadOver = true;
      } else if (reads === 2 && !isFirstReadOver) {
        secondSaveReads();
        await untilTheFirstSaveIsOver;
      }
    };
    page.$("ed-dust").click();
    await page.until(() => reads === 1, "the first save reads the record");
    page.$("ed-nr").click();
    await page.until("edPendingWrite", "a second save waits");
    page.$("ed-render").click();
    developIsPressed();
    await assertDevelopedWithoutDust(page, disk);
    assert.equal(frameInTheRecord(disk, 1).detail.nr_sensor, 0);
  },

  async developafterafailedsave(t) {
    const { page, disk } = await editorOnAFrameWithDust(t),
      { held: untilDevelopIsPressed, letGo: developIsPressed } = hold();
    let isSaveUnderWay = false;
    disk.before = async (what, path) => {
      if (what !== "write" || path !== RECORD) return;
      isSaveUnderWay = true;
      await untilDevelopIsPressed;
    };
    disk.isFull = (path) => path === RECORD;
    page.$("ed-dust").click();
    await page.until(() => isSaveUnderWay, "the save under way");
    page.$("ed-render").click();
    developIsPressed();
    await page.until(() => page.saysInTheEditor.some((text) => text.startsWith("not kept: ")) && !page.$("ed-render").disabled, "Develop is over");
    await page.noMoreWork();
    assert.ok(!page.saysInTheEditor.includes("developed"));
    assert.equal(frameInTheRecord(disk, 1).dust, true);
  },
};
