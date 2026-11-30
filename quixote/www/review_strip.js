// SPDX-License-Identifier: GPL-2.0-or-later
// The strip bar: the preview drawn as it comes, clicks and drags on it.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// the strip bar: the preview's raw drawn whole as the live bar draws it
// (no strip.png: the box does no image work), or the live bar copied once
// the preview ended
async function bar(raw, cal) {
  const px = await ft("previewPx"),
    L = px * 6,
    n = Math.floor(raw.length / L);
  if (!n) return null;
  await ft("liveBegin", cal, px);
  // raw's last use (load): moved to the worker
  return barOf(
    await ft.t("liveRows", [raw.buffer], raw.subarray(0, n * L), px),
    n,
  );
}
// engine rows (d.w px across each) -> a bar canvas `lines` wide, `across`
// high: the d.h rows drawn over the first `rows` lines (default one a
// line, d.w px across; lines past them stay black)
function barOf(d, lines, rows = d.h, across = d.w) {
  const o = new OffscreenCanvas(d.w, d.h),
    c = document.createElement("canvas");
  o.getContext("2d").putImageData(
    new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
    0,
    0,
  );
  c.width = Math.max(lines, rows);
  c.height = across;
  const x = c.getContext("2d");
  x.fillStyle = "#000";
  x.fillRect(0, 0, c.width, c.height);
  x.setTransform(0, 1, 1, 0, 0, 0);
  x.drawImage(o, 0, 0, c.height, rows);
  return c;
}
function copyBar() {
  const l = lv.bar || $("live");
  if (l.width < 2) return null;
  const c = document.createElement("canvas");
  c.width = lv.line || l.width;
  c.height = l.height;
  c.getContext("2d").drawImage(l, 0, 0);
  return c;
}
// the strip bar: the preview as it comes in, then strip.png with the boxes
// cal: the engine has the preview's calibration (liveBegin); bad: the
// engine refused; bar: the rows as scanned (#live shows the print over
// them while Invert is on)
const LV0 = () => ({ cal: 0, n: 0, px: 0, line: 0, bad: 0, bar: null });
let lv = LV0();
function liveReset() {
  const c = $("live");
  lv = LV0();
  invReset();
  c.width = 1;
  c.height = 1;
  stripShown = null;
  drawMarks();
}
// the bar sized to n, the image's lines (its header's, or the box's
// progress), until rows are drawn
function liveSize(n) {
  const c = $("live");
  if (!n || !lv.px || lv.line || c.width === n) return;
  c.width = n;
  c.height = lv.px;
  lv.n = n;
  lv.bar = document.createElement("canvas");
  lv.bar.width = n;
  lv.bar.height = lv.px;
  drawMarks();
}
// the live bar's next rows (whole lines), drawn as scanned and then moved
// to the stream; only the engine refusing stops it (the end then from
// this browser's file: previewDone)
async function liveFeed(p, chunk) {
  const c = $("live");
  if (!lv.bad)
    try {
      if (!lv.px) lv.px = await ft("previewPx");
      liveSize(p.lines || lv.n);
      if (!lv.cal) {
        const cal = p.cal();
        if (!cal) throw new Error("no calibration before the image");
        await ft("liveBegin", cal, lv.px);
        lv.cal = 1;
      }
      // a view, not a copy: liveRows copies it (structured clone),
      // streamFeed then moves it (its last use)
      const d = await ft("liveRows", chunk, lv.px);
      const o = new OffscreenCanvas(d.w, d.h);
      o.getContext("2d").putImageData(
        new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
        0,
        0,
      );
      // into the bar as scanned, and on screen unless the print is
      for (const t of [lv.bar, invShown() ? null : c]) {
        if (!t || t.width < 2) continue;
        const x = t.getContext("2d");
        x.setTransform(0, 1, 1, 0, 0, 0);
        x.drawImage(o, 0, lv.line);
        x.setTransform(1, 0, 0, 1, 0, 0);
      }
      lv.line += d.h;
    } catch (e) {
      lv.bad = 1;
    }
  await streamGrow(p, chunk);
  if (inv.on) invRender();
}
let stripShown = null;
function drawStrip() {
  const c = $("live");
  // Invert: once the stream has rows (the whole strip in so far)
  $("inv").disabled = !(pvOk && (pvImg || (lv.bar && lv.line)));
  if ($("inv").disabled && inv.on) {
    inv.on = 0;
    $("inv").setAttribute("aria-pressed", "false");
  }
  if (inv.on) invRender();
  const i = inv.on && inv.img ? inv.img : pvImg || lv.bar;
  inv.shown = !!i && i === inv.img;
  // the bar redrawn only when its image changed (another bar or print,
  // or #live resized elsewhere); live rows draw themselves (liveFeed)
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
// the pointer in the strip bar's own pixels
function livePos(e) {
  // the strip drawn inside its box (object-fit: contain: a wide bar
  // shows it at its height, centred)
  const c = $("live"),
    r = c.getBoundingClientRect(),
    k = Math.min(r.width / c.width, r.height / c.height),
    x0 = (r.width - c.width * k) / 2,
    y0 = (r.height - c.height * k) / 2;
  return [(e.clientX - r.left - x0) / k, (e.clientY - r.top - y0) / k];
}
const frameAt = (x, y) =>
  frames.find((f) => x >= f.x && x <= f.x + f.w && y >= f.y && y <= f.y + f.h);
// a click picks the frame under the pointer; a drag on empty film draws
function liveDown(e) {
  const [x, y] = livePos(e),
    f = frameAt(x, y);
  if (f) {
    tapAt = { n: f.n, x };
    return pick(f.n);
  }
  lvDrag = { x0: x, y0: y, x1: x, y1: y, moved: 0 };
  $("live").setPointerCapture(e.pointerId);
}
function liveMove(e) {
  if (!lvDrag) {
    const [x, y] = livePos(e),
      f = frame(sel);
    // the split line follows the pointer over the selected frame
    cutAt = f && y >= f.y && y <= f.y + f.h ? x : 0;
    drawMarks();
    return;
  }
  const [x, y] = livePos(e);
  lvDrag.x1 = x;
  lvDrag.y1 = y;
  lvDrag.moved ||= Math.abs(x - lvDrag.x0) + Math.abs(y - lvDrag.y0) > 4;
  drawMarks();
}
async function liveUp(e) {
  const d = lvDrag;
  lvDrag = null;
  drawMarks();
  if (!d || !d.moved) return;
  const box = [
    Math.min(d.x0, d.x1),
    Math.min(d.y0, d.y1),
    Math.abs(d.x1 - d.x0),
    Math.abs(d.y1 - d.y0),
  ];
  // the add in turn with the other edits: its refusal is doEdit's status
  const r = await doEdit("add", null, () => ft("frameAdd", box, meta));
  if (!r) return;
  await pick(r.n[0]);
  st("frame " + r.n[0] + " drawn: confirm it to scan it");
}
