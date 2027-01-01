// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const connectedScannerId = () => api("/api/status").then((s) => s.scanner_id, () => null);

async function storedFocusCurveOrEmpty() {
  const r = await fetch("/api/focus.txt", { headers: H() });
  if (r.ok) return r.text();
  if (r.status === 404) return "";
  throw new Error("/api/focus.txt: " + r.status);
}

let settingsReadForScanner = "";
let focusCurveInUseOrNull = null;
async function hasReadAnotherFocusCurve() {
  const lensErr = (e) => st(plainAfterLog("focus.txt", e, "the scanner's lens settings could not be read"), 1);
  let focusCurve;
  try {
    focusCurve = await storedFocusCurveOrEmpty();
  } catch (e) {
    lensErr(e);
    return false;
  }
  if (focusCurve === focusCurveInUseOrNull) return false;
  await ft("lens", focusCurve).then(() => (focusCurveInUseOrNull = focusCurve), lensErr);
  return true;
}
async function scannerSettingsRead() {
  const scannerId = await connectedScannerId();
  focusCurveInUseOrNull = null;
  await hasReadAnotherFocusCurve();
  const dmax = await fetch("/api/dmax.txt", { headers: H() });
  if (dmax.ok || dmax.status === 404)
    await ft("dmaxLoad", dmax.ok ? await dmax.text() : "").catch((e) =>
      st(plainAfterLog("dmax.txt", e, "the scanner's Dmax settings could not be read"), 1),
    );
  settingsReadForScanner = scannerId || "";
}
async function scannerSettingsReadAgainForNewSettings() {
  const scannerId = await connectedScannerId();
  if (!scannerId) return;
  if (scannerId !== settingsReadForScanner) await scannerSettingsRead();
  else if (!(await hasReadAnotherFocusCurve())) return;
  estRedo();
}
