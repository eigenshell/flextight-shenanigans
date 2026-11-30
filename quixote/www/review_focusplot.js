// SPDX-License-Identifier: GPL-2.0-or-later
// The focus plot: the crops' sharpness and the offset taken.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// focus: the crops' sharpness against their offsets and the offset
// taken; a window's peak shaded +-DOF95/2 (its frames' dof, ftw_job_json):
// how far it may drift and stay at >= 95 % sharpness
let fz = [],
  fzAt = null;
function fzReset() {
  fz = [];
  fzAt = null;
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
    h = fzAt ? fzAt[2] : 0,
    os = fz.map((p) => p[0]).concat(fzAt ? [fzAt[0] - h, fzAt[0] + h] : []),
    lo = Math.min(...os) - 250,
    hi = Math.max(...os) + 250,
    ss = fz.map((p) => p[1]),
    a = Math.min(...ss),
    b = Math.max(...ss),
    X = (o) => P + ((o - lo) / (hi - lo)) * (W - 2 * P),
    Y = (v) => H - P - (b > a ? (v - a) / (b - a) : 0.5) * (H - 3 * P);
  x.fillStyle = BED;
  x.fillRect(0, 0, W, H);
  if (h) {
    x.fillStyle = SC.done + "26";
    x.fillRect(X(fzAt[0] - h), P, X(fzAt[0] + h) - X(fzAt[0] - h), H - 2 * P);
  }
  x.lineWidth = d;
  x.strokeStyle = SC.confirmed + "88";
  x.beginPath();
  [...fz]
    .sort((p, q) => p[0] - q[0])
    .forEach((p, i) =>
      i ? x.lineTo(X(p[0]), Y(p[1])) : x.moveTo(X(p[0]), Y(p[1])),
    );
  x.stroke();
  x.fillStyle = SC.confirmed;
  for (const p of fz) {
    x.beginPath();
    x.arc(X(p[0]), Y(p[1]), 2.5 * d, 0, 7);
    x.fill();
  }
  if (fzAt) {
    const m = X(fzAt[0]);
    x.strokeStyle = SC.done;
    x.beginPath();
    x.moveTo(m, P);
    x.lineTo(m, H - P);
    x.stroke();
  }
}
