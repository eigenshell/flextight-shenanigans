// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const printCache = new Map(),
  PRINT_CACHE_MAX_ENTRIES = 8,
  PRINT_CACHE_MAX_BYTES = 64 << 20;
const bcKey = (n, edge, src) =>
  [n, edge, src, kOf(n).join(" "), turnOf(n), dustOf(n) ? "dust" : "", scanStockId(), printInputGeneration].join("|");
function bcGet(key) {
  const e = printCache.get(key);
  if (!e) return null;
  printCache.delete(key);
  printCache.set(key, e);
  return e.bm;
}
function bcPut(key, bm) {
  printCache.set(key, { bm, bytes: bm.width * bm.height * 4 });
  let total = 0;
  for (const e of printCache.values()) total += e.bytes;
  for (const [k, e] of printCache) {
    if (printCache.size <= PRINT_CACHE_MAX_ENTRIES && total <= PRINT_CACHE_MAX_BYTES) break;
    if (k === key || e.bm === bigPrint) continue;
    e.bm.close();
    total -= e.bytes;
    printCache.delete(k);
  }
}
function bcClear() {
  for (const e of printCache.values()) if (e.bm !== bigPrint) e.bm.close();
  printCache.clear();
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
