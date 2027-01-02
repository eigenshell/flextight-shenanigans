// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { FOLDER, FRAMES, RECORD, SCAN_ID } from "../film.mjs";
import { until } from "../page.mjs";
import { confirmFrame, everythingIsWritten, frameInTheRecord, frameIsSaved, openEditor, openReview,
  theReviewIsAtRest } from "../review.mjs";

const SCAN = "scans/" + FOLDER + "/";
const SECOND_RECORD = RECORD.replace("preview1", "preview2");
const PREVIEWED_WITHIN_MS = 15000;
const SCHEMA_WITHOUT_NUMBERS = 12;
const ANOTHER_FRAMES_DATA = "the pixels of a frame no record names";

const numbersInTheRecord = (disk, record = RECORD) => disk.json(record).frames.map(({ number }) => number),
  rawFiles = (disk) => disk.ls(SCAN + "raw/").map((path) => path.slice((SCAN + "raw/").length)).filter((name) => !name.startsWith("preview")),
  rawFileOf = (disk, n, record = RECORD) => frameInTheRecord(disk, n, record).raw?.file,
  everyOtherFile = (disk, ...changing) =>
    Object.fromEntries(disk.ls(SCAN).filter((path) => !changing.includes(path) && !path.endsWith("scan.log"))
      .map((path) => [path, Buffer.from(disk.bytes(path)).toString("base64")])),
  labels = (page) => page.run("drawnFrameMarks.map(({ label }) => String(label)).join()"),
  button = (page, words) => page.$("jobs").querySelectorAll("button").find(({ textContent }) => textContent === words),
  logLinesOf = async (page, topicAsked) => {
    await page.run("Promise.all([...scanLogs].map(scanLogWrite))");
    const text = await page.run("ft")("logRead", page.disk.bytes(SCAN + "scan.log").slice());
    return text.split("\n").filter(Boolean).map((line) => JSON.parse(line)).filter(({ topic }) => topic === topicAsked);
  };
const confirmedBeforeThePageOpened = (...numbers) => ({ areFramesWhole: true, frames: Object.fromEntries(numbers.map((n) => [n, { decision: "confirmed" }])) });
async function scanFrame(page, n) {
  await confirmFrame(page, n);
  await frameIsSaved(page, n);
  await everythingIsWritten(page);
}
async function halfAFrame(page, n) {
  const before = rawFiles(page.disk).length,
    isImageDataHere = () => page.run("[...writersByWindowTask.values()].some((q) => q.begun || q.blks.length)");
  page.onSocket = () => ({ send: (message) => !message.startsWith("ack ") || !isImageDataHere() });
  await confirmFrame(page, n);
  await page.until(() => rawFiles(page.disk).length > before, "half of frame " + n);
  page.onSocket = null;
}

export const checks = {
  async skipamiddleframe(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    assert.equal(labels(page), "A,B,C");
    assert.deepEqual(numbersInTheRecord(disk), [null, null, null]);
    await scanFrame(page, 1);
    await page.run("pick(2)");
    page.$("skip").click();
    await page.until('stateOf(frame(2)) === "skipped"', "frame 2 skipped");
    await scanFrame(page, 3);
    assert.deepEqual(rawFiles(disk), ["1_01.dng", "1_02.dng"]);
    assert.deepEqual([rawFileOf(disk, 1), rawFileOf(disk, 3)], ["raw/1_01.dng", "raw/1_02.dng"]);
    assert.equal(labels(page), "1,B,2");
    await scanFrame(page, 2);
    assert.equal(rawFileOf(disk, 2), "raw/1_03.dng");
    assert.equal(labels(page), "1,3,2");
    assert.ok(Buffer.from(disk.bytes(SCAN + "raw/1_03.dng")).includes("frame=3"), "the DNG says frame 3");
  },

  async scannedoutoforder(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    for (const n of [3, 1, 2]) await scanFrame(page, n);
    assert.deepEqual(numbersInTheRecord(disk), [2, 3, 1]);
    assert.deepEqual([1, 2, 3].map((n) => rawFileOf(disk, n)), ["raw/1_02.dng", "raw/1_03.dng", "raw/1_01.dng"]);
  },

  async onewindowinfilmorder(t) {
    const film = await t.landed(confirmedBeforeThePageOpened(3, 2)),
      { disk } = film,
      page = await openReview(t, { film });
    for (const n of [2, 3]) await frameIsSaved(page, n);
    await everythingIsWritten(page);
    assert.deepEqual(page.posted.map(({ frames }) => frames), [[2, 3]]);
    assert.deepEqual(numbersInTheRecord(disk), [null, 1, 2]);
  },

  async cancelaqueuedframe(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    await halfAFrame(page, 1);
    await confirmFrame(page, 2);
    await page.until('jobOf(2) && jobOf(2).state === "queued"', "frame 2 waits");
    page.$("clr").click();
    await page.until("!jobOf(2)", "the queue cleared");
    assert.equal(labels(page), "1,B,C");
    page.$("stop").click();
    await page.until("!writersByWindowTask.size && framesToRetry.has(1)", "the scan stopped");
    await page.noMoreWork();
    await everythingIsWritten(page);
    assert.deepEqual(numbersInTheRecord(disk), [null, null, null]);
    assert.deepEqual(rawFiles(disk), []);
    assert.equal(labels(page), "A,B,C");
    await scanFrame(page, 3);
    assert.equal(rawFileOf(disk, 3), "raw/1_01.dng");
    const numbered = await logLinesOf(page, "frame.numbered"),
      givenBack = await logLinesOf(page, "frame.number_given_back");
    assert.deepEqual(numbered.map(({ frame, letter, number }) => [frame, letter, number]), [[1, "A", 1], [3, "C", 1]]);
    assert.deepEqual(givenBack.map(({ frame, letter, number }) => [frame, letter, number]), [[1, "A", 1]]);
  },

  async middlesavefails(t) {
    t.expectError(/no room/);
    const film = await t.landed(confirmedBeforeThePageOpened(1, 2, 3)),
      { disk } = film;
    let writes = 0;
    disk.isFull = (path) => path === SCAN + "raw/1_02.dng" && writes++ > 0;
    const page = await openReview(t, { film });
    for (const n of [1, 3]) await frameIsSaved(page, n);
    await page.noMoreWork();
    await everythingIsWritten(page);
    assert.deepEqual(numbersInTheRecord(disk), [1, 2, 3]);
    assert.deepEqual(rawFiles(disk), ["1_01.dng", "1_03.dng"]);
    const before = everyOtherFile(disk, RECORD);
    disk.isFull = () => false;
    button(page, "Retry").click();
    await frameIsSaved(page, 2);
    await everythingIsWritten(page);
    assert.equal(rawFileOf(disk, 2), "raw/1_02.dng");
    assert.deepEqual(everyOtherFile(disk, RECORD, SCAN + "raw/1_02.dng"), before);
  },

  async reloadedhalfway(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    await scanFrame(page, 3);
    await halfAFrame(page, 1);
    assert.deepEqual(numbersInTheRecord(disk), [2, null, 1]);
    const reloaded = await page.reload();
    await frameIsSaved(reloaded, 1);
    await everythingIsWritten(reloaded);
    assert.deepEqual(rawFiles(disk), ["1_01.dng", "1_02.dng"]);
    assert.deepEqual([rawFileOf(disk, 3), rawFileOf(disk, 1)], ["raw/1_01.dng", "raw/1_02.dng"]);
  },

  async rescankeepsthenumber(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    await scanFrame(page, 3);
    await scanFrame(page, 1);
    const { task } = frameInTheRecord(disk, 3).raw;
    await page.run("pick(3)");
    button(page, "Rescan").click();
    const rescanned = disk.json(RECORD).frames.findIndex(({ n }) => n === 1);
    await until(() => [1, 3].some((n) => rawFileOf(disk, n).endsWith("_2.dng")), "the rescan");
    await everythingIsWritten(page);
    await page.noMoreWork();
    assert.ok(task && rescanned === 0);
    assert.deepEqual(numbersInTheRecord(disk), [2, null, 1]);
    assert.deepEqual(rawFiles(disk), ["1_01.dng", "1_02_2.dng"]);
    assert.equal(rawFileOf(disk, 1), "raw/1_02_2.dng");
  },

  async secondstripgoeson(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    for (const n of [3, 1]) await scanFrame(page, n);
    page.$("add").click();
    await page.until(() => disk.at(SECOND_RECORD) && disk.text(SECOND_RECORD) && disk.json(SECOND_RECORD).frames.length === FRAMES && !page.run("pvOpen()"),
      "the second strip's preview", PREVIEWED_WITHIN_MS);
    await theReviewIsAtRest(page, SCAN_ID.replace("preview1", "preview2"));
    const second = disk.json(SECOND_RECORD);
    assert.deepEqual(second.frames.map(({ n }) => n), [4, 5, 6]);
    assert.equal(second.first_frame, 4);
    assert.equal(labels(page), "A,B,C");
    page.run("framePpiOverride[5] = Math.min(...longSidePxByPpi.keys())");
    const { x, y, w, h } = page.run("frame(5)");
    await page.run("crop(frame(5), " + JSON.stringify({ x, y, w: w / 2, h: h / 2 }) + ")");
    await scanFrame(page, 5);
    assert.equal(rawFileOf(disk, 5, SECOND_RECORD), "raw/2_03.dng");
    assert.deepEqual(numbersInTheRecord(disk), [2, null, 1]);
    const reloaded = await page.reload();
    await theReviewIsAtRest(reloaded, SCAN_ID.replace("preview1", "preview2"));
    assert.equal(labels(reloaded), "A,3,C");
    assert.deepEqual(reloaded.run("frames.map(({ n }) => n).join()"), "4,5,6");
  },

  async olderfolderopens(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    for (const n of [1, 2]) await scanFrame(page, n);
    page.close();
    const older = disk.json(RECORD);
    older.schema = SCHEMA_WITHOUT_NUMBERS;
    delete older.first_frame;
    for (const frame of older.frames) delete frame.number;
    disk.put(RECORD, older);
    const before = everyOtherFile(disk, RECORD),
      developed = [],
      opened = await openReview(t, { film, onOp: (op) => void (/^(render|jpeg|dng)Begin/.test(op) && developed.push(op)) });
    assert.equal(labels(opened), "1,2,C");
    await opened.run("scanSave()");
    await everythingIsWritten(opened);
    assert.deepEqual(numbersInTheRecord(disk), [1, 2, null]);
    assert.deepEqual(everyOtherFile(disk, RECORD), before);
    assert.deepEqual(developed, []);
    await scanFrame(opened, 3);
    assert.equal(rawFileOf(disk, 3), "raw/1_03.dng");
  },

  async filesnorecordnames(t) {
    const film = await t.landed(),
      { disk } = film,
      strangers = [SCAN + "raw/1_01.dng", SCAN + "out/thumbs/2_04.jpg"],
      emptyStranger = SCAN + "raw/1_05.dng";
    for (const path of strangers) disk.put(path, ANOTHER_FRAMES_DATA);
    disk.put(emptyStranger);
    const page = await openReview(t, { film });
    await scanFrame(page, 1);
    assert.equal(rawFileOf(disk, 1), "raw/1_06.dng");
    for (const path of strangers) assert.equal(disk.text(path), ANOTHER_FRAMES_DATA);
    assert.ok(disk.at(emptyStranger), "another frame's empty file stays");
  },

  async hiddenfromthelisting(t) {
    const film = await t.landed(),
      { disk } = film,
      hidden = SCAN + "raw/1_01.dng";
    disk.put(hidden, ANOTHER_FRAMES_DATA);
    const page = await openReview(t, { film });
    page.world.libTree = ((list) => async (...args) => {
      const files = await list(...args);
      for (const path of [...files.keys()]) if (path.endsWith(".dng")) files.delete(path);
      return files;
    })(page.world.libTree);
    await scanFrame(page, 1);
    assert.equal(rawFileOf(disk, 1), "raw/1_02.dng");
    assert.equal(disk.text(hidden), ANOTHER_FRAMES_DATA);
  },

  async numberissavedbeforethefile(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film }),
      numbersWhenAFileIsMade = [];
    disk.before = (what, path) => {
      if (what === "open" && path.startsWith(SCAN + "raw/1_")) numbersWhenAFileIsMade.push(numbersInTheRecord(disk)[1]);
    };
    await scanFrame(page, 2);
    assert.deepEqual(numbersWhenAFileIsMade, [1]);
  },

  async numbernotsaved(t) {
    t.expectError(/./);
    const film = await t.landed({ areFramesWhole: true }),
      { disk } = film,
      page = await openReview(t, { film });
    disk.isFull = (path) => path === RECORD;
    await confirmFrame(page, 2);
    await page.until("framesToRetry.has(2) && !writersByWindowTask.size && !jobOf(2)", "frame 2 not saved");
    await page.noMoreWork();
    assert.deepEqual(rawFiles(disk), []);
    disk.isFull = () => false;
    button(page, "Retry").click();
    await frameIsSaved(page, 2);
    await everythingIsWritten(page);
    assert.equal(rawFileOf(disk, 2), "raw/1_01.dng");
  },

  async namedbyitsnumber(t) {
    const film = await t.landed({ frames: { 1: { number: 7, dust: false }, 2: { number: 5 }, 3: { number: 6 } } }),
      { disk } = film,
      page = await openReview(t, { film });
    await page.run("pick(1)");
    assert.equal(page.$("ftab").textContent, "07");
    await scanFrame(page, 1);
    const { raw } = frameInTheRecord(disk, 1);
    assert.equal(raw.file, "raw/1_07.dng");
    assert.ok(Buffer.from(disk.bytes(SCAN + raw.file)).includes("frame=7"), "the DNG says frame 7");
    await openEditor(page, 1);
    assert.equal(page.$("ed-no").textContent, "7");
    page.$("ed-render").click();
    await page.until(() => frameInTheRecord(disk, 1).out, "the JPEG in the record");
    const { out } = frameInTheRecord(disk, 1);
    assert.deepEqual([out.file, out.thumb], ["out/1_07.jpg", "out/thumbs/1_07.jpg"]);
    await page.until('!$("ed-render").disabled', "Develop over");
  },
};
