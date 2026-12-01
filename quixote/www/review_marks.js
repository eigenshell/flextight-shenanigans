// SPDX-License-Identifier: GPL-2.0-or-later
// The frames' boxes, numbers and states over the strip bar.
// A part of the review screen: review.js lists the parts.
"use strict";

// the frames over the bar (#marks: the bar itself stays the image, the
// live rows drawn into it): each box in its state's colour, its number
// and state on a dark backing (the word left out where the box is too
// narrow), the selected one ringed white; sized in css px (the bar is
// scaled to fit). Skip as the selected frame allows. marks: what was
// drawn, per frame
let marks = [];
// the labels' text (index.html's --ink)
const INK = "#111";
// a frame left out (skipped): dark stripes over it
function hatch(x, f, k) {
  x.save();
  x.beginPath();
  x.rect(f.x, f.y, f.w, f.h);
  x.clip();
  x.strokeStyle = "#000b";
  x.lineWidth = 5 * k;
  x.beginPath();
  for (let d = -f.h; d < f.w; d += 11 * k) {
    x.moveTo(f.x + d, f.y + f.h);
    x.lineTo(f.x + d + f.h, f.y);
  }
  x.stroke();
  x.restore();
}
const MONO =
  'ui-monospace,"SF Mono","Cascadia Mono","DejaVu Sans Mono",Consolas,Menlo,monospace';
function drawMarks() {
  qLate(1); // the states from qt
  const f0 = frame(sel);
  if (f0) {
    const r = inRun(f0);
    $("skip").disabled = r;
    $("skip").title = r ? RUN(f0) : "";
  }
  const c = $("live"),
    o = $("marks"),
    w = c.width,
    h = c.height;
  o.width = w;
  o.height = h;
  marks = [];
  const cw = Math.min(c.clientWidth, (c.clientHeight * w) / h),
    k = cw > 0 && w > 1 ? w / cw : 1,
    x = o.getContext("2d"),
    pad = 3 * k,
    big = 13 * k,
    small = 11 * k;
  x.textBaseline = "top";
  for (const f of frames) {
    const s = stateOf(f),
      on = f.n === sel,
      lw = (on ? 4 : 2) * k;
    // a frame newer than qt: drawn once it is fresh
    if (s === undefined) continue;
    if (s === "skipped") hatch(x, f, k);
    x.lineWidth = lw;
    x.strokeStyle = SC[s];
    x.strokeRect(f.x + lw / 2, f.y + lw / 2, f.w - lw, f.h - lw);
    if (on) {
      x.lineWidth = 2 * k;
      x.strokeStyle = "#fff";
      const d = lw + k;
      x.strokeRect(f.x + d, f.y + d, f.w - 2 * d, f.h - 2 * d);
    }
    // the split line: where `c` would cut the selected frame
    if (on && cutAt > f.x && cutAt < f.x + f.w) {
      x.save();
      x.setLineDash([5 * k, 4 * k]);
      x.lineWidth = 2 * k;
      x.strokeStyle = "#fff";
      x.beginPath();
      x.moveTo(cutAt, f.y);
      x.lineTo(cutAt, f.y + f.h);
      x.stroke();
      x.restore();
    }
    // the lines that fit: the number, the state whole or a word a line
    const room = f.w - 2 * lw - 4 * pad,
      L = [[String(f.n), "bold " + big + "px " + MONO, INK, big]];
    x.font = "bold " + big + "px " + MONO;
    if (x.measureText(L[0][0]).width <= room) {
      x.font = small + "px " + MONO;
      const ws = x.measureText(s).width <= room ? [s] : s.split(" ");
      if (ws.every((t) => x.measureText(t).width <= room))
        for (const t of ws) L.push([t, x.font, INK, small]);
    }
    const tall = () => L.reduce((a, l) => a + l[3] * 1.15, 2 * pad);
    while (L.length > 1 && tall() > f.h - 2 * lw - 2 * pad) L.pop();
    if (L.length === 2 && L[1][0] !== s) L.pop();
    let tw = 0;
    const th = tall() - pad;
    for (const [t, fo] of L) {
      x.font = fo;
      tw = Math.max(tw, x.measureText(t).width);
    }
    const x0 = f.x + lw + (on ? 3 * k : 0) + pad,
      y0 = f.y + lw + (on ? 3 * k : 0) + pad;
    x.fillStyle = SC[s];
    x.fillRect(x0, y0, tw + 2 * pad, th + pad);
    let y = y0 + pad;
    for (const [t, fo, col, sz] of L) {
      x.font = fo;
      x.fillStyle = col;
      x.fillText(t, x0 + pad, y);
      y += sz * 1.15;
    }
    marks.push({ n: f.n, state: s, on, text: L.map((l) => l[0]).join(" ") });
  }
  // the edge check's out-of-band blocks: a band along the strip
  x.fillStyle = "rgba(220, 40, 40, 0.35)";
  for (const [a, z] of edgeMarks) x.fillRect(a, 0, z - a, h);
  if (lvDrag && lvDrag.moved) {
    const x0 = Math.min(lvDrag.x0, lvDrag.x1),
      y0 = Math.min(lvDrag.y0, lvDrag.y1);
    x.save();
    x.setLineDash([6 * k, 4 * k]);
    x.lineWidth = 2 * k;
    x.strokeStyle = SC.confirmed;
    x.strokeRect(
      x0,
      y0,
      Math.abs(lvDrag.x1 - lvDrag.x0),
      Math.abs(lvDrag.y1 - lvDrag.y0),
    );
    x.restore();
  }
  editButtons();
}
