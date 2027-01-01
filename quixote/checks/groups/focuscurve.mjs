// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { mkdtempSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { emptyLibrary } from "../film.mjs";

const HOLDER = "24x217";
const SCANNER_ID = "FP00000001";
const PAGE_BYTES = 0x222;
const SIGNATURE_AT = 0x2c;
const SCANNER_ID_AT = 0x37;
const SLOTS_AT = 0x42;
const SLOT_BYTES = 24;
const CCD_LENS_DRUM_BY_SLOT = { 3: [299500, 1000000, 576000], 7: [316000, 530000, 144000], 16: [466000, 834000, 280000], 18: [60000, 218000, 96000] };
const PREVIEWED_WITHIN_MS = 15000;

function fileOfTheScannersPage() {
  const page = Buffer.alloc(PAGE_BYTES);
  page.write("IMACON    ", SIGNATURE_AT);
  page.write(SCANNER_ID, SCANNER_ID_AT);
  for (const [slot, steps] of Object.entries(CCD_LENS_DRUM_BY_SLOT))
    page.write(steps.map((value) => String(value).padStart(7) + ",").join(""), SLOTS_AT + slot * SLOT_BYTES);
  const file = join(mkdtempSync(join(tmpdir(), "scanner-page-")), "page");
  writeFileSync(file, page);
  return file;
}

export const checks = {
  async scannerspositionsafterapreview(t) {
    const server = await t.serverWithTheFilm({ env: { FTIO_FAKE_SCANNER_ID: SCANNER_ID, FTIO_FAKE_MOTOR_POSITIONS_PAGE: fileOfTheScannersPage() } }),
      curvesInTheEngine = [],
      page = await t.page({ server, disk: emptyLibrary(), onOp: (op, args) => void (op === "lens" && curvesInTheEngine.push(args[0])) });
    await page.until('$("holder").options.length > 1 && !$("scan").disabled', "the scan button");
    assert.deepEqual(curvesInTheEngine, [""]);
    const asWhenTheLoaderSaidTheScannerId = "settingsReadForScanner = " + JSON.stringify(SCANNER_ID);
    page.run(asWhenTheLoaderSaidTheScannerId);
    page.$("holder").value = HOLDER;
    page.$("scan").click();
    await page.until("!pvOpen() && scanHasPageJob && frames.length && !calls.size && !workUnderWay.size", "the preview", PREVIEWED_WITHIN_MS);
    assert.equal(curvesInTheEngine.length, 2);
    assert.match(curvesInTheEngine[1], new RegExp("^# motor positions in scanner " + SCANNER_ID + "\n"));
    await page.run("scannerSettingsReadAgainForNewSettings()");
    assert.equal(curvesInTheEngine.length, 2);
    await page.run("mpReadSource()");
    assert.equal(page.$("mp-source").textContent, "In use: the motor positions read from the scanner.");
    const changed = curvesInTheEngine[1].replace(/^p = .*\n/m, "p = 0.00036\n");
    await page.run("api('/api/focus.txt', { method: 'PUT', body: " + JSON.stringify(changed) + " }).then(scannerSettingsReadAgainForNewSettings)");
    assert.equal(curvesInTheEngine.length, 3);
    assert.match(curvesInTheEngine[2], /^p = 0.00036$/m);
  },
};
