// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let openScan = null,
  openScanId = "",
  scanOpened = Promise.resolve(false),
  film = null,
  libftVersion = "";
let lastScanStep = Promise.resolve(null);
function scanStep(run) {
  const sc = openScan;
  if (!sc) return Promise.resolve(null);
  const p = lastScanStep.then(() => run(sc));
  lastScanStep = p.catch(() => null);
  return p;
}
function scanChange(change) {
  return scanStep(async (sc) => {
    const r = await ft("scanChange", sc.frames, change);
    sc.frames = r.frames;
    if (r.film) {
      sc.stock = r.stock;
      sc.look = r.look;
    }
    return r;
  }).catch((e) => {
    st(e.message, 1);
    return null;
  });
}
function scanDecode() {
  return scanStep(async (sc) => {
    const r = await ft("scanDecode", sc.frames);
    return openScan === sc ? r : null;
  }).catch((e) => {
    st(e.message, 1);
    return null;
  });
}
function scanSync() {
  return scanChange({
    op: "sync",
    frames: frames.map((f) => ({
      n: f.n,
      decision: dec[f.n],
      ppi: ppiOf(f.n),
      focus_probe: probeOf(f.n),
      fastest: fastestOf(f.n),
      hdr: hdrOf(f.n),
      dust: dustOf(f.n),
      detail: nrOf(f.n),
      print: printEditGenerations.isPrintRead ? { name: nm[f.n], cmyd: kOf(f.n), rotate: turnOf(f.n) } : undefined,
    })),
    film,
  });
}
function scanPrune() {
  scanChange({ op: "prune", keep: frames.map((f) => f.n) });
}
let scanDue = null,
  scanWriting = null;
function scanSave() {
  if (!openScan || !ctl()) return Promise.resolve(false);
  if (scanDue && scanDue.scan !== openScan) scanFlush();
  if (!scanDue) {
    let y;
    const d = (scanDue = { id: openScanId, scan: openScan, p: new Promise((r) => (y = r)), y });
    (scanWriting || Promise.resolve()).then(() => scanDue === d && scanFlush());
  }
  return scanDue.p;
}
function scanFlush() {
  const d = scanDue;
  if (!d) return scanWriting || Promise.resolve(true);
  scanDue = null;
  if (!ctl()) {
    d.y(false);
    return d.p;
  }
  scanWriting = d.p;
  d.p.then(() => scanWriting === d.p && (scanWriting = null));
  (d.scan === openScan ? scanSync() : lastScanStep).then(() => {
    if (!ctl()) return d.y(false);
    scanWrite(d.id, d.scan).then(
      () => d.y(true),
      (e) => {
        st(e.message, 1);
        d.y(false);
      },
    );
  });
  return d.p;
}
function holdWritersFromNowOnUntilTheScanIsRead() {
  let opened;
  scanOpened = new Promise((y) => (opened = y));
  return opened;
}
async function closeTheLastScanAfterItsPendingSave() {
  await scanFlush();
  openScan = null;
  openScanId = "";
}
async function scanOpen(s) {
  await libReady();
  if (s !== cur) return false;
  let r;
  try {
    if (!libWritable()) throw new Error("no library open for writing (the Library card)");
    if (!libftVersion) libftVersion = await ft("version");
    r = await scanRead(s);
  } catch (e) {
    st("scan " + s + ": " + (e.name === "NotFoundError" ? "not in the library" : libErr(e)), 1);
    return false;
  }
  if (s !== cur) return false;
  if (r.state !== "ok") {
    st("scan " + s + ": " + r.state + ": " + r.why + ": not opened (nothing written)", 1);
    return false;
  }
  openScan = r.scan;
  openScanId = s;
  return true;
}
async function edits() {
  const s = cur,
    sc = openScan;
  if (!sc) return;
  const r = await scanDecode();
  if (!r || s !== cur || openScan !== sc) return;
  dec = r.dec;
  framePpiOverride = r.ppi;
  frameProbeOverride = r.focus_probe;
  frameFastestOverride = r.fastest;
  frameHdrOverride = r.hdr;
  dusts = r.dust;
  nrs = r.detail;
  try {
    await printFrom(sc);
  } catch (e) {
    st("print: " + e.message, 1);
    const unknownStockFallsBackTo = ems.find((x) => x.mode === "negative") || ems[0];
    await ft("printNew", unknownStockFallsBackTo.id);
  }
  if (s !== cur) return;
  await printSync();
  await filmCtrls();
}
const framesWrittenByTask = new Map(),
  framesWhoseLastDngFailed = new Set();
const taskKey = (boot, id) => (boot || 0) + "." + id;
function recordFrameWrittenByTask(key, n) {
  if (!framesWrittenByTask.has(key)) framesWrittenByTask.set(key, new Set());
  framesWrittenByTask.get(key).add(n);
}
async function scanLanded() {
  const sc = openScan,
    r = await scanDecode();
  if (!r || openScan !== sc) return;
  framesWrittenByTask.clear();
  framesWhoseLastDngFailed.clear();
  for (const [boot, task, n] of r.ledger) recordFrameWrittenByTask(taskKey(boot, task), n);
  for (const n of r.failed) {
    framesWhoseLastDngFailed.add(n);
    framesToRetry.add(n);
  }
  framesWithDngInLibrary = r.landed;
}
function scanFailed(q, n, why) {
  if (!openScan || openScanId !== q.s) return;
  scanChange({ op: "failed", n, why: String(why || "failed") });
  scanSave();
}
