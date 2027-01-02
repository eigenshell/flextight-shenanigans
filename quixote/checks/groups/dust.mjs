// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { FOLDER, FRAMES, RECORD } from "../film.mjs";
import { confirmFrame, everythingIsWritten, frameInTheRecord, frameIsSaved, openReview, theReviewIsAtRest } from "../review.mjs";

const EVERY_FRAME = Array.from({ length: FRAMES }, (_, at) => at + 1);
const EVERY_FRAME_OFF = Object.fromEntries(EVERY_FRAME.map((n) => [n, { dust: false }]));
const DEVELOPED_WITHIN_MS = 15000;
const NOTHING_IS_DEVELOPED = "!vw.renderingFrameKey && !workUnderWay.size && !writersByWindowTask.size";

const dustInTheRecord = (disk) => disk.json(RECORD).frames.map(({ dust }) => dust);
const dustOnThePage = (page) => EVERY_FRAME.map((n) => page.run("dustOf(" + n + ")"));
const jpegsOf = (disk) => disk.ls("scans/" + FOLDER + "/out/").filter((path) => path.endsWith(".jpg")).map((path) => path.split("/out/")[1]).sort();
async function reviewThatDevelops(t, film) {
  film.disk.local.skipDevelopment = "0";
  const page = await openReview(t, { film });
  page.run("canDevelop = true; reviewSlimSync()");
  return page;
}
async function developed(page) {
  await page.until(NOTHING_IS_DEVELOPED, "nothing left to develop", DEVELOPED_WITHIN_MS);
  await everythingIsWritten(page);
}

export const checks = {
  async dustoffisremembered(t) {
    const film = await t.landed(),
      { disk } = film,
      page = await openReview(t, { film });
    assert.deepEqual(dustInTheRecord(disk), EVERY_FRAME.map(() => true));
    assert.deepEqual(dustOnThePage(page), EVERY_FRAME.map(() => true));
    await page.run("pick(2)");
    page.$("fdust").click();
    await everythingIsWritten(page);
    const onlyFrame2IsOff = EVERY_FRAME.map((n) => n !== 2);
    assert.deepEqual(dustInTheRecord(disk), onlyFrame2IsOff);
    const reloaded = await page.reload();
    await theReviewIsAtRest(reloaded);
    assert.deepEqual(dustOnThePage(reloaded), onlyFrame2IsOff);
    await reloaded.run("scanSave()");
    await everythingIsWritten(reloaded);
    assert.deepEqual(dustInTheRecord(disk), onlyFrame2IsOff);
  },

  async olderscanstaysoff(t) {
    const film = await t.landed({ frames: EVERY_FRAME_OFF, scan: { jpeg: true } }),
      { disk } = film,
      page = await reviewThatDevelops(t, film);
    await confirmFrame(page, 1);
    await frameIsSaved(page, 1);
    await developed(page);
    const { out } = frameInTheRecord(disk, 1);
    assert.equal(out.dust, false);
    const jpegs = jpegsOf(disk),
      reloaded = await page.reload();
    await theReviewIsAtRest(reloaded);
    reloaded.run("canDevelop = true; reviewSlimSync()");
    await reloaded.run("scanSave()");
    await developed(reloaded);
    assert.deepEqual(dustOnThePage(reloaded), EVERY_FRAME.map(() => false));
    assert.deepEqual(dustInTheRecord(disk), EVERY_FRAME.map(() => false));
    assert.deepEqual(frameInTheRecord(disk, 1).out, out);
    assert.deepEqual(jpegsOf(disk), jpegs);
  },

  async dustcannotrun(t) {
    const film = await t.landed({ scan: { jpeg: true } }),
      { disk } = film,
      page = await reviewThatDevelops(t, film);
    page.onOp = (op) => (op === "renderAbort" ? everythingIsWritten(page) : null);
    await confirmFrame(page, 1);
    await frameIsSaved(page, 1);
    await developed(page);
    const first = frameInTheRecord(disk, 1);
    assert.ok(first.out, "no JPEG: " + page.text("qsw"));
    assert.deepEqual([first.dust, first.out.dust], [true, false]);
    assert.match(page.text("qsw"), /frame 1: developed without dust removal: /);
    assert.equal(page.$("qsw").classList.contains("err"), false);
    page.$("jobs").querySelectorAll("button").find((button) => button.textContent === "Rescan").click();
    await page.until(() => frameInTheRecord(disk, 1).raw.file !== first.raw.file, "the rescan's DNG", DEVELOPED_WITHIN_MS);
    await developed(page);
    const again = frameInTheRecord(disk, 1);
    assert.notEqual(again.out.file, first.out.file);
    assert.deepEqual(again.earlier, []);
    assert.deepEqual(jpegsOf(disk), [again.out.file, again.out.thumb].map((path) => path.replace("out/", "")).sort());
  },
};
