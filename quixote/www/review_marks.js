// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let drawnFrameMarks = [];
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
    x = o.getContext("2d");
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
    drawnFrameMarks.push({ n: f.n, state: s, on, text: f.n + " " + s });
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
  drawFrameLabels();
  editButtons();
}
function drawFrameLabels() {
  const band = $("flab"),
    c = $("live");
  if (!band) return;
  const r = c.getBoundingClientRect(),
    b = band.getBoundingClientRect(),
    scale = c.width > 1 && c.height > 0 ? Math.min(r.width / c.width, r.height / c.height) : 0,
    x0 = r.left - b.left + (r.width - c.width * scale) / 2;
  band.replaceChildren(
    ...drawnFrameMarks.map((m) => {
      const f = frame(m.n),
        t = document.createElement("span");
      t.className = m.on ? "fl on" : "fl";
      t.style.setProperty("--c", FRAME_STATE_COLOURS[m.state]);
      t.style.left = x0 + (f.x + f.w / 2) * scale + "px";
      t.textContent = m.n;
      t.title = m.state;
      t.onclick = () => pickAsAsked(frame(m.n));
      return t;
    }),
  );
}
