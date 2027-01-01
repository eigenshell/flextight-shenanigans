// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function bar(raw, cal) {
  const px = await ft("previewPx"),
    rawLineBytes = px * 6,
    n = Math.floor(raw.length / rawLineBytes);
  if (!n) return null;
  await ft("liveBegin", cal, px);
  return barOf(
    await ft.t("liveRows", [raw.buffer], raw.subarray(0, n * rawLineBytes), px),
    n,
  );
}
function barOf(engineRows, barLines, drawnLines = engineRows.h, barHeightPx = engineRows.w) {
  const d = engineRows,
    o = new OffscreenCanvas(d.w, d.h),
    c = document.createElement("canvas");
  o.getContext("2d").putImageData(
    new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
    0,
    0,
  );
  c.width = Math.max(barLines, drawnLines);
  c.height = barHeightPx;
  const x = c.getContext("2d");
  x.fillStyle = "#000";
  x.fillRect(0, 0, c.width, c.height);
  x.setTransform(0, 1, 1, 0, 0, 0);
  x.drawImage(o, 0, 0, c.height, drawnLines);
  return c;
}
function copyBar() {
  const l = liveBar.scannedRows || $("live");
  if (l.width < 2) return null;
  const c = document.createElement("canvas");
  c.width = liveBar.line || l.width;
  c.height = l.height;
  c.getContext("2d").drawImage(l, 0, 0);
  return c;
}
const freshLiveBar = () => ({ engineHasCalibration: 0, n: 0, px: 0, line: 0, engineRefused: 0, scannedRows: null });
let liveBar = freshLiveBar();
function liveReset() {
  const c = $("live");
  liveBar = freshLiveBar();
  invReset();
  c.width = 1;
  c.height = 1;
  stripShown = null;
  drawMarks();
}
function liveSize(imageLines) {
  const c = $("live");
  if (!imageLines || !liveBar.px || liveBar.line || c.width === imageLines) return;
  c.width = imageLines;
  c.height = liveBar.px;
  liveBar.n = imageLines;
  liveBar.scannedRows = document.createElement("canvas");
  liveBar.scannedRows.width = imageLines;
  liveBar.scannedRows.height = liveBar.px;
  drawMarks();
}
async function liveFeed(p, chunkThatStreamGrowMovesLast, followed) {
  const c = $("live"),
    left = () => streamedPreview !== followed;
  if (!liveBar.engineRefused)
    try {
      if (!liveBar.px) {
        const px = await ft("previewPx");
        if (left()) return;
        liveBar.px = px;
      }
      liveSize(p.lines || liveBar.n);
      if (!liveBar.engineHasCalibration) {
        const cal = p.cal();
        if (!cal) throw new Error("the scanner sent no calibration: scan again");
        await ft("liveBegin", cal, liveBar.px);
        if (left()) return;
        liveBar.engineHasCalibration = 1;
      }
      const d = await ft("liveRows", chunkThatStreamGrowMovesLast, liveBar.px);
      if (left()) return;
      const o = new OffscreenCanvas(d.w, d.h);
      o.getContext("2d").putImageData(
        new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
        0,
        0,
      );
      for (const t of [liveBar.scannedRows, invShown() ? null : c]) {
        if (!t || t.width < 2) continue;
        const x = t.getContext("2d");
        x.setTransform(0, 1, 1, 0, 0, 0);
        x.drawImage(o, 0, liveBar.line);
        x.setTransform(1, 0, 0, 1, 0, 0);
      }
      liveBar.line += d.h;
    } catch (e) {
      if (left()) return;
      liveBar.engineRefused = 1;
    }
  await streamGrow(p, chunkThatStreamGrowMovesLast, followed);
  if (left()) return;
  if (invOn() && invAvailable()) invRender();
}
let stripShown = null;
function drawStrip() {
  const c = $("live");
  const printed = invOn() && invAvailable();
  if (printed) invRender();
  const i = printed && inv.img ? inv.img : pvImg || liveBar.scannedRows;
  inv.shown = !!i && i === inv.img;
  if (invShown()) invToggleEnds(true);
  if (i) {
    const w = i.naturalWidth || i.width,
      h = i.naturalHeight || i.height;
    if (i !== stripShown || c.width !== w || c.height !== h) {
      c.width = w;
      c.height = h;
      c.getContext("2d").drawImage(i, 0, 0);
      stripShown = i;
    }
  }
  drawMarks();
}
function livePos(e) {
  const c = $("live"),
    r = c.getBoundingClientRect(),
    containScale = Math.min(r.width / c.width, r.height / c.height),
    x0 = (r.width - c.width * containScale) / 2,
    y0 = (r.height - c.height * containScale) / 2;
  return [(e.clientX - r.left - x0) / containScale, (e.clientY - r.top - y0) / containScale];
}
const frameAt = (x, y) =>
  frames.find((f) => x >= f.x && x <= f.x + f.w && y >= f.y && y <= f.y + f.h);
function liveDown(e) {
  const [x, y] = livePos(e),
    f = frameAt(x, y);
  if (f) {
    lastFrameTap = { n: f.n, x };
    return pickAsAsked(f);
  }
  stripBarRubberBand = { x0: x, y0: y, x1: x, y1: y, moved: 0 };
  $("live").setPointerCapture(e.pointerId);
}
function liveMove(e) {
  if (!stripBarRubberBand) {
    const [x, y] = livePos(e),
      f = frame(sel);
    splitCutPreviewPx = f && y >= f.y && y <= f.y + f.h ? x : 0;
    drawMarks();
    return;
  }
  const [x, y] = livePos(e);
  stripBarRubberBand.x1 = x;
  stripBarRubberBand.y1 = y;
  stripBarRubberBand.moved ||= Math.abs(x - stripBarRubberBand.x0) + Math.abs(y - stripBarRubberBand.y0) > 4;
  drawMarks();
}
async function liveUp() {
  const d = stripBarRubberBand;
  stripBarRubberBand = null;
  drawMarks();
  if (!d || !d.moved) return;
  const box = [
    Math.min(d.x0, d.x1),
    Math.min(d.y0, d.y1),
    Math.abs(d.x1 - d.x0),
    Math.abs(d.y1 - d.y0),
  ];
  const fieldsOf = ({ n: [n] }, { after }) => {
      const kept = after === NOT_READ ? NOT_READ : after[n];
      return { frame: n, kept: isSameBox(kept, box) ? undefined : kept };
    },
    drawing = actionTaken("frame.added", { to: box }),
    frameDrawn = async () => {
      const added = await editOf(drawing, "frameAdd", box, meta);
      await newFrameTakesPaper(added.n[0], framesStartOnPaper(scanStockId()));
      return added;
    },
    r = await doEdit("add", null, frameDrawn, drawing, fieldsOf);
  if (!r) return;
  await pick(r.n[0]);
  st(frameSaid(r.n[0]) + " drawn: confirm it to scan it");
}
