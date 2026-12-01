// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let drawnFrameMarks = [];
const LABEL_INK_COLOUR = "#111";
function hatchSkippedFrame(x, f, k) {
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
  qLate(STALE_MARKS);
  const f0 = frame(sel);
  if (f0) {
    const r = inRun(f0);
    $("skip").disabled = r;
    $("skip").title = r ? inRunSaid(f0) : "";
  }
  const c = $("live"),
    o = $("marks"),
    w = c.width,
    h = c.height;
  o.width = w;
  o.height = h;
  drawnFrameMarks = [];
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
    const newerThanQueueTable = s === undefined;
    if (newerThanQueueTable) continue;
    if (s === "skipped") hatchSkippedFrame(x, f, k);
    x.lineWidth = lw;
    x.strokeStyle = FRAME_STATE_COLOURS[s];
    x.strokeRect(f.x + lw / 2, f.y + lw / 2, f.w - lw, f.h - lw);
    if (on) {
      x.lineWidth = 2 * k;
      x.strokeStyle = "#fff";
      const d = lw + k;
      x.strokeRect(f.x + d, f.y + d, f.w - 2 * d, f.h - 2 * d);
    }
    if (on && splitCutPreviewPx > f.x && splitCutPreviewPx < f.x + f.w) {
      x.save();
      x.setLineDash([5 * k, 4 * k]);
      x.lineWidth = 2 * k;
      x.strokeStyle = "#fff";
      x.beginPath();
      x.moveTo(splitCutPreviewPx, f.y);
      x.lineTo(splitCutPreviewPx, f.y + f.h);
      x.stroke();
      x.restore();
    }
    const room = f.w - 2 * lw - 4 * pad,
      labelLines = [[String(f.n), "bold " + big + "px " + MONO, LABEL_INK_COLOUR, big]];
    x.font = "bold " + big + "px " + MONO;
    if (x.measureText(labelLines[0][0]).width <= room) {
      x.font = small + "px " + MONO;
      const ws = x.measureText(s).width <= room ? [s] : s.split(" ");
      if (ws.every((t) => x.measureText(t).width <= room))
        for (const t of ws) labelLines.push([t, x.font, LABEL_INK_COLOUR, small]);
    }
    const tall = () => labelLines.reduce((a, l) => a + l[3] * 1.15, 2 * pad);
    while (labelLines.length > 1 && tall() > f.h - 2 * lw - 2 * pad) labelLines.pop();
    if (labelLines.length === 2 && labelLines[1][0] !== s) labelLines.pop();
    let tw = 0;
    const th = tall() - pad;
    for (const [t, fo] of labelLines) {
      x.font = fo;
      tw = Math.max(tw, x.measureText(t).width);
    }
    const x0 = f.x + lw + (on ? 3 * k : 0) + pad,
      y0 = f.y + lw + (on ? 3 * k : 0) + pad;
    x.fillStyle = FRAME_STATE_COLOURS[s];
    x.fillRect(x0, y0, tw + 2 * pad, th + pad);
    let y = y0 + pad;
    for (const [t, fo, col, sz] of labelLines) {
      x.font = fo;
      x.fillStyle = col;
      x.fillText(t, x0 + pad, y);
      y += sz * 1.15;
    }
    drawnFrameMarks.push({ n: f.n, state: s, on, text: labelLines.map((l) => l[0]).join(" ") });
  }
  x.fillStyle = "rgba(220, 40, 40, 0.35)";
  for (const [a, z] of edgeMarks) x.fillRect(a, 0, z - a, h);
  if (stripBarRubberBand && stripBarRubberBand.moved) {
    const x0 = Math.min(stripBarRubberBand.x0, stripBarRubberBand.x1),
      y0 = Math.min(stripBarRubberBand.y0, stripBarRubberBand.y1);
    x.save();
    x.setLineDash([6 * k, 4 * k]);
    x.lineWidth = 2 * k;
    x.strokeStyle = FRAME_STATE_COLOURS.confirmed;
    x.strokeRect(
      x0,
      y0,
      Math.abs(stripBarRubberBand.x1 - stripBarRubberBand.x0),
      Math.abs(stripBarRubberBand.y1 - stripBarRubberBand.y0),
    );
    x.restore();
  }
  editButtons();
}
