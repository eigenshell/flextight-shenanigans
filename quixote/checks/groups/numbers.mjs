// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { FOLDER } from "../film.mjs";
import { confirmFrame, everythingIsWritten, frameInTheRecord, frameIsSaved, openEditor, openReview } from "../review.mjs";

const SCAN = "scans/" + FOLDER + "/";
const filesIn = (disk, folder) => disk.ls(SCAN + folder).map((path) => path.slice(SCAN.length));

export const checks = {
  async namedbyitsnumber(t) {
    const film = await t.landed({ frames: { 1: { number: 7, dust: false }, 2: { number: 5 }, 3: { number: 6 } } }),
      { disk } = film,
      page = await openReview(t, { film });
    await page.run("pick(1)");
    assert.equal(page.$("ftab").textContent, "07");
    await confirmFrame(page, 1);
    await frameIsSaved(page, 1);
    await everythingIsWritten(page);
    const { raw } = frameInTheRecord(disk, 1);
    assert.equal(raw.file, "raw/1_07.dng");
    assert.ok(filesIn(disk, "raw/").includes(raw.file) && !filesIn(disk, "raw/").includes("raw/1_01.dng"));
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
