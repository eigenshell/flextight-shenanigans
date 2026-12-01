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
async function printFor(n, edge, keepInCache = 1) {
  const src = pvOk ? "previewPrint" : "";
  if (!src) return null;
  await pvDust(n);
  const keyOfTheStateAsked = bcKey(n, edge, src),
    hit = keepInCache && bcGet(keyOfTheStateAsked);
  if (hit) return hit;
  const d = await ft(src, n, edge),
    bm = await createImageBitmap(
      new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
    );
  if (keepInCache) bcPut(keyOfTheStateAsked, bm);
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
    await ftIdle();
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
