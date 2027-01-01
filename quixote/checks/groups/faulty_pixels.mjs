// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";

const SCANNER_ID = "FP00000001";
const CCD_PIXELS_READ = 7992;
const CCD_PIXEL_AT_WINDOW_X_0 = 143;
const GREEN = 1;
const CHRISTMAS_2026 = Date.UTC(2026, 11, 25) / 86400000;
const EMPTY_TABLE_OF_THREE_CHANNELS = [0, 0, 0];
const LEVEL_STEP_AND_LOW_BITS = [1, 0];
const UNKNOWN_RUN = "1".repeat(17) + CCD_PIXELS_READ.toString(2).padStart(13, "0");

const littleEndian16 = (value) => [value & 255, value >> 8];
const bytesOfBits = (bits) => bits.match(/.{1,8}/g).map((byte) => parseInt(byte.padEnd(8, "0"), 2));
const jumper = ({ pixel, jumps, largest, day }) => [GREEN, jumps, ...littleEndian16(pixel - CCD_PIXEL_AT_WINDOW_X_0), ...littleEndian16(largest), ...littleEndian16(day)];
const historyOf = (jumpers) => [...Buffer.from("DKH2" + SCANNER_ID), ...new Array(12).fill(0), ...EMPTY_TABLE_OF_THREE_CHANNELS,
  jumpers.length, ...jumpers.flatMap(jumper), ...LEVEL_STEP_AND_LOW_BITS, ...bytesOfBits(UNKNOWN_RUN.repeat(3))];

export const checks = {
  async suggestedpixelsayshowitjumped(t) {
    const page = await t.page({ server: await t.server(), hash: "#settings" });
    await page.until("ctl() && fpState", "the faulty pixels in Setup");
    assert.equal(page.$("fp-suggested").children.length, 0);
    const history = historyOf([
      { pixel: 1808, jumps: 3, largest: 31, day: CHRISTMAS_2026 },
      { pixel: 2730, jumps: 1, largest: 12, day: CHRISTMAS_2026 },
      { pixel: 3695, jumps: 2, largest: 14, day: 0 },
    ]);
    await page.run("fetch('/api/darklevels', { method: 'PUT', headers: H(), body: new Uint8Array(" + JSON.stringify(history) + ") }).then(fpRefresh)");
    assert.deepEqual([...page.$("fp-suggested").children].map((row) => row.children[0].textContent), [
      "Pixel 1808 green looks faulty: its dark level jumped 3 times, by up to 31 units (a good pixel stays within 5), last on 25 December 2026. Add it to the list?",
      "Pixel 3695 green looks faulty: its dark level jumped 2 times, by up to 14 units (a good pixel stays within 5). Add it to the list?",
    ]);
  },
};
