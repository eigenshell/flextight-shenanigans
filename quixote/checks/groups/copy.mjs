// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { FOLDER, RECORD } from "../film.mjs";
import { confirmFrame, everythingIsWritten, frameInTheRecord, frameIsSaved, openEditor, openReview } from "../review.mjs";

const LOG_IS_WRITTEN_AFTER_MS = 8000;
const AT_RESET = [0, 0, 0, 0];
const COPIED = { cmyd: [2, 0, -1, 3], tone: [0, 10, 0, 0] };
const OWN_COLOUR = { cmyd: [0, 0, 0, 4], tone: AT_RESET };
const OWN_TONE = { cmyd: AT_RESET, tone: [0, 0, 5, 0] };
const NOT_ADJUSTED = { cmyd: AT_RESET, tone: AT_RESET };

const sliders = ({ cmyd, tone }) => ({ cmyd, tone }),
  slidersInTheRecord = (disk) => disk.json(RECORD).frames.map(sliders),
  inTheEngine = async (page, n) => ({ cmyd: [...(await page.run('ft("printGet", ' + n + ")"))], tone: [...(await page.run('ft("printGetTone", ' + n + ")"))] }),
  copyButton = (page, box) => page.$(box).querySelector(".sl-copy"),
  whenCopyIs = (page, box, isOffered) => page.until(() => copyButton(page, box)?.disabled === !isOffered, "copy offered: " + isOffered),
  linesOf = async (page, disk) => {
    await page.until(() => {
      page.advance(LOG_IS_WRITTEN_AFTER_MS);
      return disk.ls("scans/" + FOLDER + "/").some((path) => path.endsWith("scan.log") && disk.text(path).includes("copied_from"));
    }, "the copy in the scan log");
    return disk.text("scans/" + FOLDER + "/scan.log");
  };

export const checks = {
  async copyinreview(t) {
    const film = await t.landed({ frames: { 1: { ...COPIED, rotate: 90 }, 3: OWN_TONE } }),
      { disk } = film,
      page = await openReview(t, { film }),
      rotations = disk.json(RECORD).frames.map(({ rotate }) => rotate);
    await page.run("pick(1)");
    await whenCopyIs(page, "keys", true);
    copyButton(page, "keys").click();
    await page.until('$("rst").textContent === "colour and tone copied to 1 frame; 1 frame left with their own"', "what the copy did");
    await everythingIsWritten(page);
    assert.deepEqual(slidersInTheRecord(disk), [COPIED, COPIED, OWN_TONE]);
    assert.deepEqual(disk.json(RECORD).frames.map(({ rotate }) => rotate), rotations);
    assert.deepEqual(await inTheEngine(page, 2), COPIED);
    await whenCopyIs(page, "keys", false);
    assert.equal(copyButton(page, "keys").title, "every other frame has its own colour or tone already");
    const log = await linesOf(page, disk);
    for (const topic of ["frame.colour", "frame.tone"]) assert.ok(log.includes(topic));
  },

  async copyundone(t) {
    const film = await t.landed({ frames: { 1: COPIED } }),
      { disk } = film,
      page = await openReview(t, { film });
    await page.run("pick(1)");
    await whenCopyIs(page, "keys", true);
    copyButton(page, "keys").click();
    await page.until('$("rst").textContent === "colour and tone copied to 2 frames"', "what the copy did");
    page.$("un").click();
    await page.until('$("rst").textContent === "copy taken back on 2 frames"', "the undo");
    await everythingIsWritten(page);
    assert.deepEqual(slidersInTheRecord(disk), [COPIED, NOT_ADJUSTED, NOT_ADJUSTED]);
    assert.deepEqual(await inTheEngine(page, 3), NOT_ADJUSTED);
    assert.equal(page.$("un").disabled, true);

    page.$("rd").click();
    await page.until('$("rst").textContent === "colour and tone copied to 2 frames"', "the redo");
    await page.run("pick(3)");
    page.run("click(0, 1)");
    page.$("un").click();
    await page.until('$("rst").textContent === "copy taken back on 1 frame; 1 frame left, changed since"', "the second undo");
    await everythingIsWritten(page);
    assert.deepEqual(sliders(frameInTheRecord(disk, 3)), { ...COPIED, cmyd: COPIED.cmyd.with(0, 3) });
    assert.deepEqual(sliders(frameInTheRecord(disk, 2)), NOT_ADJUSTED);
  },

  async nothingtocopy(t) {
    const page = await openReview(t, { film: await t.landed() });
    await page.until(() => copyButton(page, "keys").title, "the reason");
    assert.equal(copyButton(page, "keys").disabled, true);
    assert.equal(copyButton(page, "keys").title, "nothing to copy: this frame's sliders are all at 0");
    page.run("click(3, 1)");
    await whenCopyIs(page, "keys", true);
  },

  async copyineditor(t) {
    const film = await t.landed({ frames: { 1: COPIED, 3: OWN_COLOUR } }),
      { disk } = film,
      page = await openReview(t, { film });
    for (const n of [1, 2, 3]) {
      await confirmFrame(page, n);
      await frameIsSaved(page, n);
    }
    await everythingIsWritten(page);
    const before = disk.json(RECORD).frames;
    await openEditor(page, 1);
    await whenCopyIs(page, "ed-keys", true);
    copyButton(page, "ed-keys").click();
    await page.until('$("ed-say").textContent === "colour and tone copied to 1 frame; 1 frame left with their own"', "what the copy did");
    assert.deepEqual(disk.json(RECORD).frames, before.map((frame) => (frame.n === 2 ? { ...frame, ...COPIED } : frame)));
    await whenCopyIs(page, "ed-keys", false);
    await linesOf(page, disk);
  },

  async copynotkept(t) {
    t.expectError(/./);
    const film = await t.landed({ frames: { 1: COPIED } }),
      { disk } = film,
      page = await openReview(t, { film });
    for (const n of [1, 2]) {
      await confirmFrame(page, n);
      await frameIsSaved(page, n);
    }
    await everythingIsWritten(page);
    await openEditor(page, 1);
    await whenCopyIs(page, "ed-keys", true);
    disk.isFull = (path) => path === RECORD;
    copyButton(page, "ed-keys").click();
    await page.until('$("ed-say").textContent.startsWith("not kept: ")', "the refusal");
    await whenCopyIs(page, "ed-keys", true);
    assert.deepEqual(sliders(frameInTheRecord(disk, 2)), NOT_ADJUSTED);
  },
};
