// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const FRAMES_START_AT_PPI_BEFORE_ANY_PICK = 1730,
  DMAX_OFF_PPI = 1220,
  dmaxOff = (ppi) => ppi === DMAX_OFF_PPI,
  framesStartAtPpi = () => +ls("ppi") || FRAMES_START_AT_PPI_BEFORE_ANY_PICK,
  ppisTheHolderScans = () => [...longSidePxByPpi.keys()].sort((a, b) => a - b);
const dmaxSaid = (r) =>
  r.dmax == null
    ? "Dmax: not measured yet"
    : "Dmax " + r.dmax.toFixed(1) + ", measured " + r.dmax_taken + " at " + r.dmax_scale + " optics";
async function frameResolutionsRead(holder = holderOf()) {
  const sc = openScan;
  let shown = [];
  try {
    const asked = [...new Set([...PPI, sc.ppi].filter((x) => x > 0))];
    shown = await ft("resolutions", asked, holder);
  } catch (e) {
    st(textForUser(e, "the frame sizes could not be worked out: reload the page"), 1);
  }
  if (openScan !== sc) return;
  longSidePxByPpi = new Map(shown.map((r) => [r.ppi, r.px]));
  dmaxSaidByPpi = new Map(shown.map((r) => [r.ppi, dmaxSaid(r)]));
  if (!longSidePxByPpi.has(sc.ppi)) framesStartAtTheNearestTheHolderScans(sc);
}
function framesStartAtTheNearestTheHolderScans(sc) {
  const ps = ppisTheHolderScans();
  if (!ps.length) return;
  const nearest = ps.findLast((p) => p < sc.ppi) || ps[0];
  logSay("resolution", "frames start at " + nearest + " ppi: the holder does not scan " + sc.ppi);
  sc.ppi = nearest;
  scanSave();
}
const frameResolutionsReadForThePreview = (previewHead) =>
  openScan ? frameResolutionsRead((previewHead.match(/^holder=(.+)$/m) || [])[1]) : undefined;
function framePpiCtrl(n, locked) {
  const s = $("fppi"),
    ps = ppisTheHolderScans(),
    ppi = ppiOf(n),
    isScannable = longSidePxByPpi.has(ppi);
  s.innerHTML = "";
  for (const p of ps) s.append(new Option(p + " ppi", p));
  if (!isScannable && ppi) s.append(new Option(ppi + (ps.length ? " ppi (not on this holder)" : " ppi"), ppi));
  s.value = String(ppi);
  s.disabled = locked;
  s.title = "resolution of this frame (" + keyFor("res-") + " / " + keyFor("res+") + ")" +
    (isScannable ? ". " + dmaxSaidByPpi.get(ppi) : "");
}
async function framePpiPick(n, ppi) {
  if (await frameSet(n, ppi, probeOf(n), "frame.resolution")) ls("ppi", "" + ppi);
}
function resStep(d) {
  const ps = ppisTheHolderScans(),
    now = ppiOf(sel),
    next = d > 0 ? ps.find((p) => p > now) : ps.findLast((p) => p < now);
  if (sel && next) framePpiPick(sel, next);
  else actionTaken("frame.resolution", { frame: sel, from: now, to: next || (d > 0 ? "higher" : "lower") }).notDone();
}
