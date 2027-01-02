// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { FOLDER, SCAN_ID } from "../film.mjs";

const scannedFrame = (n, turnMadeWith, turnNow) => ({
  rotate: turnNow,
  raw: { file: "raw/1_0" + n + ".dng", bytes: 4, sha256: "ab".repeat(32), task: 1, boot: 1, columns: null, rows: null },
  out: { file: "out/1_0" + n + ".jpg", thumb: "out/thumbs/1_0" + n + ".jpg", libft: "1", emulsion: "generic-neg", paper: "",
         cmyd: [0, 0, 0, 0], tone: [0, 0, 0, 0], rotate: turnMadeWith, dust: false, detail: { nr_sensor: 1, nr_chroma: 2 } },
});
const percentOf = (text) => Number(/^(-?[\d.]+)%$/.exec(text)[1]);
const leftOf = ({ style }) => percentOf(style.left) + percentOf(style.width) / 2;

export const checks = {
  async contactsheet(t) {
    const film = await t.landed({ areFramesWhole: true, frames: { 1: scannedFrame(1, 90, 0), 3: scannedFrame(3, 180, 180) } }),
      page = await t.page({ ...film, hash: "#lib" }),
      stripsShown = () => page.$("lib").querySelectorAll(".vw-strip");
    await page.until(() => page.$("lib") && stripsShown().length, "the cover of " + FOLDER);
    assert.equal(stripsShown().length, 1, SCAN_ID + " is one row");
    const [strip] = stripsShown(),
      places = strip.querySelectorAll("i");
    assert.deepEqual(places.map(({ dataset }) => dataset.thumb), [1, 3].map((n) => "out/thumbs/1_0" + n + ".jpg"));
    assert.deepEqual(places.map(({ style }) => style.rotate), ["-90deg", "-180deg"]);
    assert.equal(strip.style.width, "100%");
    const [first, third] = places.map(leftOf);
    assert.ok(first < 34 && third > 66, "the gap between them is kept: " + [first, third]);
  },
};
