// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let focusCropSharpness = [],
  focusTakenWithHalfDof = null;
function fzReset() {
  focusCropSharpness = [];
  focusTakenWithHalfDof = null;
  $("fz").hidden = true;
}
function plot() {
  const c = $("fz"),
    d = devicePixelRatio,
    W = 240 * d,
    H = 64 * d,
    P = 8 * d;
  c.hidden = false;
  c.width = W;
  c.height = H;
  const x = c.getContext("2d"),
    h = focusTakenWithHalfDof ? focusTakenWithHalfDof[2] : 0,
    os = focusCropSharpness.map((p) => p[0]).concat(focusTakenWithHalfDof ? [focusTakenWithHalfDof[0] - h, focusTakenWithHalfDof[0] + h] : []),
    lo = Math.min(...os) - 250,
    hi = Math.max(...os) + 250,
    ss = focusCropSharpness.map((p) => p[1]),
    a = Math.min(...ss),
    b = Math.max(...ss),
    X = (o) => P + ((o - lo) / (hi - lo)) * (W - 2 * P),
    Y = (v) => H - P - (b > a ? (v - a) / (b - a) : 0.5) * (H - 3 * P);
  x.fillStyle = BED_FILL_COLOUR;
  x.fillRect(0, 0, W, H);
  if (h) {
    x.fillStyle = FRAME_STATE_COLOURS.done + "26";
    x.fillRect(X(focusTakenWithHalfDof[0] - h), P, X(focusTakenWithHalfDof[0] + h) - X(focusTakenWithHalfDof[0] - h), H - 2 * P);
  }
  x.lineWidth = d;
  x.strokeStyle = FRAME_STATE_COLOURS.confirmed + "88";
  x.beginPath();
  [...focusCropSharpness]
    .sort((p, q) => p[0] - q[0])
    .forEach((p, i) =>
      i ? x.lineTo(X(p[0]), Y(p[1])) : x.moveTo(X(p[0]), Y(p[1])),
    );
  x.stroke();
  x.fillStyle = FRAME_STATE_COLOURS.confirmed;
  for (const p of focusCropSharpness) {
    x.beginPath();
    x.arc(X(p[0]), Y(p[1]), 2.5 * d, 0, 7);
    x.fill();
  }
  if (focusTakenWithHalfDof) {
    const m = X(focusTakenWithHalfDof[0]);
    x.strokeStyle = FRAME_STATE_COLOURS.done;
    x.beginPath();
    x.moveTo(m, P);
    x.lineTo(m, H - P);
    x.stroke();
  }
}
