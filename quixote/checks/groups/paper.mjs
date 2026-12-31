// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { FOLDER, FRAMES, RECORD } from "../film.mjs";
import { confirmFrame, everythingIsWritten, frameInTheRecord, frameIsSaved, openEditor, openReview, startScansAtOnce,
  theReviewIsAtRest } from "../review.mjs";

const FILM = "kodak-gold-200";
const FILM_WITHOUT_PAPERS = "generic-neg";
const [START, PICKED, OTHER] = ["kodak-endura", "kodak-royal", "kodak-portra-endura"];
const SCHEMA_WITH_ONE_PAPER_PER_SCAN = 11;
const ALL = Array.from({ length: FRAMES }, (_, index) => index + 1);
const DEVELOPED_WITHIN_MS = 15000;
const PREVIEWED_WITHIN_MS = 15000;
const WHOLE_STRIP_OPS = /^(printEmulsion|printPaper)$/;

const everyFrame = (settings) => Object.fromEntries(ALL.map((n) => [n, { dust: false, ...settings }])),
  papersInTheRecord = (disk) => disk.json(RECORD).frames.map(({ paper }) => paper),
  papersInTheEngine = async (page) => Promise.all(ALL.map((n) => page.run('ft("paperOfFrame", ' + n + ")"))),
  latestPickSaid = (page, n) => page.run('(({ topic, fields }) => logSentence({ topic, ...fields }))(scanLogLatest(openScanId, "paper.chosen", ' + n + "))"),
  select = (page, id, value) => {
    page.$(id).value = value;
    return page.$(id).onchange();
  };
async function reviewOnAPaper(t, { frames = {}, scan = {} } = {}) {
  const film = await t.landed({ frames: { ...everyFrame({ paper: START }), ...frames }, scan: { emulsion: FILM, paper: START, jpeg: true, ...scan } });
  return { film, disk: film.disk, page: await openReview(t, { film }) };
}
async function pickPaper(page, n, paper) {
  await page.run("pick(" + n + ")");
  await select(page, "ppaper", paper);
  assert.equal(page.run("paperOf(" + n + ")"), paper);
}

export const checks = {
  async twopapers(t) {
    const { page, disk } = await reviewOnAPaper(t);
    await page.run("pick(1)");
    await page.run("pick(2)");
    await page.until("!calls.size && !preBusy", "the frames drawn");
    const asked = [];
    page.onOp = (op, args) => void asked.push([op, args[0]]);
    await pickPaper(page, 2, PICKED);
    await page.until("!calls.size && !preBusy", "the frame drawn again");
    page.onOp = null;
    assert.deepEqual([...new Set(asked.filter(([op]) => op === "previewPrint").map(([, n]) => n))], [2]);
    assert.deepEqual(asked.filter(([op]) => WHOLE_STRIP_OPS.test(op)), []);
    assert.equal(disk.local.paper, PICKED);
    assert.equal(latestPickSaid(page, 2), "frame 2, Kodak Endura Premier \u2192 Kodak Royal");
    await pickPaper(page, 3, "");
    assert.equal(latestPickSaid(page, 3), "frame 3, Kodak Endura Premier \u2192 no paper");
    await pickPaper(page, 3, START);
    const papers = [START, PICKED, START];
    assert.deepEqual(await papersInTheEngine(page), papers);
    await everythingIsWritten(page);
    assert.deepEqual(papersInTheRecord(disk), papers);
    assert.equal(disk.json(RECORD).paper, START);

    const reloaded = await page.reload();
    await theReviewIsAtRest(reloaded);
    startScansAtOnce(reloaded);
    reloaded.run("canDevelop = true; reviewSlimSync()");
    assert.deepEqual(await papersInTheEngine(reloaded), papers);
    for (const n of [1, 2]) {
      await confirmFrame(reloaded, n);
      await frameIsSaved(reloaded, n);
    }
    await everythingIsWritten(reloaded);
    assert.deepEqual([1, 2].map((n) => frameInTheRecord(disk, n).out.paper), [START, PICKED]);
    assert.deepEqual(papersInTheRecord(disk), papers);
  },

  async paperineditor(t) {
    const { page, disk } = await reviewOnAPaper(t, { frames: { 2: { dust: false, paper: PICKED } }, scan: { jpeg: false } });
    await confirmFrame(page, 2);
    await frameIsSaved(page, 2);
    await everythingIsWritten(page);
    await openEditor(page, 2);
    assert.equal(page.$("ed-paper").value, PICKED);
    select(page, "ed-paper", OTHER);
    await page.until(() => frameInTheRecord(disk, 2).paper === OTHER, "the pick saved");
    assert.deepEqual(papersInTheRecord(disk), [START, OTHER, START]);
    assert.equal(disk.json(RECORD).paper, START);
    assert.equal(disk.local.paper, OTHER);
    page.$("ed-render").click();
    await page.until(() => frameInTheRecord(disk, 2).out?.paper === OTHER, "the frame developed on its paper", DEVELOPED_WITHIN_MS);
    select(page, "ed-film", FILM_WITHOUT_PAPERS);
    await page.until(() => disk.json(RECORD).emulsion === FILM_WITHOUT_PAPERS, "the film saved");
    assert.deepEqual(papersInTheRecord(disk), ALL.map(() => ""));
    assert.equal(frameInTheRecord(disk, 2).out.paper, OTHER);
    assert.equal(disk.local.paper, OTHER);
  },

  async lastpaperpicked(t) {
    const { page, disk } = await reviewOnAPaper(t);
    await pickPaper(page, 2, PICKED);
    await everythingIsWritten(page);
    page.$("add").click();
    const papersOfTheNewPreview = () => disk.ls("scans/" + FOLDER + "/").filter((path) => path.endsWith(".json"))
      .map((path) => disk.json(path)).find(({ paper }) => paper === PICKED)?.frames.map(({ paper }) => paper);
    await page.until(() => papersOfTheNewPreview()?.length === FRAMES && !page.run("pvOpen()"), "the added preview", PREVIEWED_WITHIN_MS);
    assert.deepEqual(papersOfTheNewPreview(), ALL.map(() => PICKED));
  },

  async olderscanpaper(t) {
    const film = await t.landed({ frames: everyFrame({}), scan: { emulsion: FILM, paper: START, jpeg: true } }),
      { disk } = film,
      older = disk.json(RECORD);
    older.schema = SCHEMA_WITH_ONE_PAPER_PER_SCAN;
    for (const frame of older.frames) delete frame.paper;
    older.frames[0].out = { file: "out/1_01.jpg", thumb: "out/thumbs/1_01.jpg", libft: "1", emulsion: FILM, paper: PICKED,
                            cmyd: [0, 0, 0, 0], tone: [0, 0, 0, 0], rotate: 0, dust: false, detail: { nr_sensor: 1, nr_chroma: 2 } };
    disk.put(RECORD, older);
    disk.local.paper = PICKED;
    const developed = [],
      page = await openReview(t, { film, onOp: (op) => void (/^(render|jpeg)/.test(op) && developed.push(op)) });
    assert.deepEqual(await papersInTheEngine(page), ALL.map(() => START));
    await page.run("pick(3)");
    assert.equal(page.$("ppaper").value, START);
    await page.run("scanSave()");
    await everythingIsWritten(page);
    assert.deepEqual(papersInTheRecord(disk), ALL.map(() => START));
    assert.deepEqual(frameInTheRecord(disk, 1).out, older.frames[0].out);
    assert.deepEqual(developed, []);
  },

  async paperfallsback(t) {
    const { page, disk } = await reviewOnAPaper(t, { frames: { 2: { dust: false, paper: PICKED }, 3: { dust: false, paper: "" } } });
    await page.run("pick(2)");
    await select(page, "pfilm", "kodak-portra-160");
    await everythingIsWritten(page);
    assert.deepEqual(papersInTheRecord(disk), [START, PICKED, ""]);
    await select(page, "pfilm", FILM_WITHOUT_PAPERS);
    await everythingIsWritten(page);
    assert.deepEqual(papersInTheRecord(disk), ALL.map(() => ""));
    assert.equal(disk.json(RECORD).paper, "");
    assert.equal(page.$("ppaper").disabled, true);
    disk.local.paper = PICKED;
    assert.deepEqual([FILM, FILM_WITHOUT_PAPERS].map((film) => page.run('framesStartOnPaper("' + film + '")')), [PICKED, ""]);
  },

  async paperofasplitframe(t) {
    const { page, disk } = await reviewOnAPaper(t);
    await pickPaper(page, 2, PICKED);
    await page.run("splitFrame()");
    await page.until("frames.length === " + (FRAMES + 1), "the frame split");
    const addedFrame = () => page.run("frames.map(({ n }) => n)").find((n) => !ALL.includes(n));
    await everythingIsWritten(page);
    assert.equal(frameInTheRecord(disk, addedFrame()).paper, PICKED);
    page.$("un").click();
    await page.until("frames.length === " + FRAMES + " && !calls.size", "the split undone");
    await everythingIsWritten(page);
    assert.deepEqual(papersInTheRecord(disk), [START, PICKED, START]);

    await pickPaper(page, 3, OTHER);
    await page.run("pick(2)");
    await page.run("mergeNext()");
    await page.until("frames.length === " + (FRAMES - 1), "the frames merged");
    await everythingIsWritten(page);
    assert.equal(frameInTheRecord(disk, 2).paper, PICKED);
    page.$("un").click();
    await page.until("frames.length === " + FRAMES + " && !calls.size", "the merge undone");
    await everythingIsWritten(page);
    assert.deepEqual(papersInTheRecord(disk), [START, PICKED, OTHER]);

    const { x, y, w, h } = page.run("frame(1)"),
      box = JSON.stringify({ x, y, w: w * 0.4, h }),
      drag = JSON.stringify({ x0: x + w * 0.5, y0: y, x1: x + w, y1: y + h, moved: true });
    await page.run("crop(frame(1), " + box + ', "right")');
    await page.run("stripBarRubberBand = " + drag + "; liveUp()");
    await page.until("frames.length === " + (FRAMES + 1) + " && !calls.size", "the frame drawn");
    await everythingIsWritten(page);
    assert.equal(frameInTheRecord(disk, addedFrame()).paper, OTHER);
  },
};
