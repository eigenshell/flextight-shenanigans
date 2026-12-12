// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const printCache = new Map(),
  PRINT_CACHE_MAX_ENTRIES = 8,
  PRINT_CACHE_MAX_BYTES = 64 << 20;
const bcKey = (n, edge, src, nr) =>
  [n, edge, src, kOf(n).join(" "), turnOf(n), dustOf(n) ? "dust" : "",
   nr.nr_sensor + "/" + nr.nr_chroma, scanStockId(), printInputGeneration].join("|");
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
const pvNrErr = new Map(),
  pvNrOf = (n) => (pvNrErr.has(n) || reviewSlim() ? NR_OFF : nrOf(n));
async function printFor(n, edge, keepInCache = 1) {
  const src = pvOk ? "previewPrint" : "";
  if (!src) return null;
  await pvDust(n);
  const nr = pvNrOf(n);
  await ft("detail", n, nr);
  const keyOfTheStateAsked = bcKey(n, edge, src, nr),
    hit = keepInCache && bcGet(keyOfTheStateAsked);
  if (hit) return hit;
  let d;
  try {
    d = await ft(src, n, edge);
  } catch (e) {
    if (!(nr.nr_sensor > 0)) throw e;
    pvNrErr.set(n, textForUser(e, "it could not run: the preview shows the frame without it"));
    st("frame " + n + ": noise reduction on the preview: " + pvNrErr.get(n), 1);
    return printFor(n, edge, keepInCache);
  }
  const bm = await createImageBitmap(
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
