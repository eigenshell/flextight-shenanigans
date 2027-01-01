// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const edgeMarks = [];
const fm = { ok: 0, warn: "" };
let focusMapHolderType = "";
const localClock = () => {
  const d = new Date();
  return [d.getFullYear(), d.getMonth() + 1, d.getDate(), d.getHours(), d.getMinutes(), d.getSeconds()];
};
async function mapBoot() {
  if (fm.ok || !ctl()) return;
  const [t, s] = await Promise.all([
    get("/api/focusmap"),
    api("/api/focusmap/status").catch(() => null),
  ]);
  fm.warn = "";
  fm.warn = await ft("focusmapBoot", t || "", s);
  estRedo();
  fm.ok = 1;
}
let settingsReadForScanner = "";
let focusCurveInUseOrNull = null;
async function hasReadAnotherFocusCurve() {
  const lens = await fetch("/api/focus.txt", { headers: H() });
  const lensErr = (e) => st(plainAfterLog("focus.txt", e, "the scanner's lens settings could not be read"), 1);
  if (!lens.ok && lens.status !== 404) {
    lensErr(lens.status);
    return false;
  }
  const focusCurve = lens.ok ? await lens.text() : "";
  if (focusCurve === focusCurveInUseOrNull) return false;
  await ft("lens", focusCurve).then(() => (focusCurveInUseOrNull = focusCurve), lensErr);
  return true;
}
async function scannerSettingsRead() {
  const scannerId = await mpConnectedScannerId();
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
  const scannerId = await mpConnectedScannerId();
  if (!scannerId) return;
  if (scannerId !== settingsReadForScanner) await scannerSettingsRead();
  else if (!(await hasReadAnotherFocusCurve())) return;
  fm.ok = 0;
  await mapBoot();
}
const putLineTheEnginesMapAlreadyHas = (scanId, line, causes) =>
  api("/api/focusmap", { method: "PUT", body: line }).then(
    () => scanLog(scanId, "focus.map_updated", { line }, causes),
    (e) => fmSay("focus map: " + e.message, undefined, scanId),
  );
function fmSay(m, errorOrUndefined, scanIdOrUndefined) {
  scanLogMessage("focus map", m, scanIdOrUndefined, errorOrUndefined);
  const el = $("fmw"),
    old = el.textContent ? el.textContent.split("\n") : [];
  if (!old.includes(m)) el.textContent = old.concat(m).join("\n");
}
function edgeFollow(j, td, checks) {
  const s = cur;
  let edgeBegun = 0,
    bad = 0;
  td.onEachInTurnWithReplay(async (e) => {
    if (s !== cur || bad || (e.p && e.p.crop)) return;
    const edge = (await checks).edge;
    if (!edge) return;
    try {
      if (e.ev === "lines") {
        if (!edgeBegun) {
          const cal = e.p.cal();
          if (!cal) throw new Error("the scanner sent no calibration: scan again");
          if (focusMapHolderType) await ft("focusmapUse", focusMapHolderType);
          estRedo();
          await ft("edgeBegin", edge.bucket, cal, e.p.head, edge.along_mm, meta || null);
          edgeBegun = 1;
        }
        await edgeSay(j, await ft("edgeLines", e.b), s);
      } else if (e.ev === "end" && edgeBegun) {
        const result = await ft("edgeEnd");
        scanLog(s, "focus.edge_check", { frames: j.frames, result }, [taskStateLine(td.options.boot, td.options.id)]);
        await edgeSay(j, result, s);
        const line = await ft("edgeJoinStrip", s);
        if (line) {
          estRedo();
          await putLineTheEnginesMapAlreadyHas(s, line);
        }
      }
    } catch (err) {
      bad = 1;
      fmSay(what(j) + ": edge check: " + textForUser(err, "it could not run") + " (not checked)", err, s);
    }
  });
}
async function edgeSay(j, r, scanId) {
  const e = await ft("edgeSaid", what(j), r);
  for (const m of e.said) fmSay(m, undefined, scanId);
  edgeMarks.push(...e.marks);
  if (e.said.length) drawMarks();
}
