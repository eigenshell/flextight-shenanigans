// SPDX-License-Identifier: GPL-2.0-or-later
// The large view's prints: cached, and the neighbours printed ahead.
// A part of the review screen: review.js lists the parts.
"use strict";

// the large view's prints as ImageBitmaps, by everything they were
// printed from (frame, edge, source, clicks, turn, emulsion and eg:
// index.html, bumped by each call that changes what a print reads);
// the least recently used goes first past 8 or 64 MB; the one on screen
// is never closed
const BC = new Map(),
  BC_MAX = 8,
  BC_BYTES = 64 << 20;
const bcKey = (n, edge, src) =>
  [n, edge, src, kOf(n).join(" "), turnOf(n), dustOf(n) ? "dust" : "", emOf(), eg].join("|");
function bcGet(key) {
  const e = BC.get(key);
  if (!e) return null;
  BC.delete(key);
  BC.set(key, e);
  return e.bm;
}
function bcPut(key, bm) {
  BC.set(key, { bm, bytes: bm.width * bm.height * 4 });
  let total = 0;
  for (const e of BC.values()) total += e.bytes;
  for (const [k, e] of BC) {
    if (BC.size <= BC_MAX && total <= BC_BYTES) break;
    if (k === key || e.bm === bigPrint) continue;
    e.bm.close();
    total -= e.bytes;
    BC.delete(k);
  }
}
function bcClear() {
  for (const e of BC.values()) if (e.bm !== bigPrint) e.bm.close();
  BC.clear();
}
// frame n's print at edge px along: cached, else printed from the
// preview (no window is kept here); null without it. keep 0: not cached
// (1:1 zoom). The key is taken before the call: the state it was asked for
async function printFor(n, edge, keep = 1) {
  const src = pvOk ? "previewPrint" : "";
  if (!src) return null;
  await pvDust(n);
  const key = bcKey(n, edge, src),
    hit = keep && bcGet(key);
  if (hit) return hit;
  const d = await ft(src, n, edge),
    bm = await createImageBitmap(
      new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
    );
  if (keep) bcPut(key, bm);
  return bm;
}
// the selection's neighbours printed while the worker is idle (no call
// in flight or queued: index.html's ftIdle, kept by the worker's last
// answer), one at a time, each at the edge it will be shown at; a user
// action drops the ones not yet started. preBusy: one waiting for the
// worker or printing
let pre = [],
  preBusy = 0;
function prefetch() {
  const i = frames.findIndex((f) => f.n === sel);
  pre =
    zoomed || i < 0 ? [] : [frames[i - 1], frames[i + 1]].filter(Boolean);
  preNext();
}
const preDrop = () => (pre = []);
async function preNext() {
  if (preBusy || !pre.length) return;
  preBusy = 1;
  try {
    // a call sent as the worker went idle (the answer's own reader
    // comes first): idle again first
    while (calls.size) await ftIdle();
    // the list as it is now (a pick meanwhile set it anew, a user action
    // dropped it)
    const f = pre.shift();
    if (f)
      await edgeOf(f)
        .then((edge) => printFor(f.n, edge))
        .catch(() => null);
  } finally {
    preBusy = 0;
  }
  preNext();
}
