// SPDX-License-Identifier: GPL-2.0-or-later
// The open scan's record (scans/<id>/scan.json): read, kept in step with
// the page and written whole; its frames written or failed (the ledger).
// A part of the review screen: review.js lists the parts.
"use strict";

// The open scan (scans/<id>/scan.json, v3: library.js) as this page holds
// it: read once as its review opens (scanOpen), every change made here
// (scanSync takes the page's maps over), written whole by scanSave; every
// read comes from it. null: none open (no library, the scan not in it,
// broken or newer: said, nothing written). scanAt: its id
let scan = null,
  scanAt = "",
  // the scan's read (review(): in flight or done, true once open); a
  // writer pulled meanwhile waits for it
  scanOpened = Promise.resolve(false),
  // the print's film and paper as last read (filmCtrls): the scan's
  // stock and look
  film = null,
  // libft's version (the engine's): a JPEG's recipe (frames[].out.libft)
  ftVersion = "";
// The scan's frames are the engine's to change (qx_scan_record.c: an
// entry made with its defaults when missing, the frames by number):
// one step at a time, in call order, each on the frames as the step
// before left them; what comes back is put into the same scan object
// (its readers and scanSave see one object). A write (scanFlush) waits
// for the steps queued before it. scanQ: the last step
let scanQ = Promise.resolve(null);
// run(sc) on the open scan sc once the steps before are through -> its
// promise (null: no scan open)
function scanStep(run) {
  const sc = scan;
  if (!sc) return Promise.resolve(null);
  const p = scanQ.then(() => run(sc));
  scanQ = p.catch(() => null);
  return p;
}
// a change to the scan's frames ({op, ...}, qx_scan_record.h) -> a
// promise of the engine's answer ({frames, gone: the files it names no
// more, ...}; null: no scan, or the engine refused: said)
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
// the scan's frames read back once the changes before are in -> a
// promise of the page's maps and ledger (scanDecode in ftweb.js; null:
// no scan, another opened meanwhile, or the engine refused: said)
function scanDecode() {
  return scanStep(async (sc) => {
    const r = await ft("scanDecode", sc.frames);
    return scan === sc ? r : null;
  }).catch((e) => {
    st(e.message, 1);
    return null;
  });
}
// the page's maps into the scan: each frame's decision, resolution,
// peek and dust removal; its name, clicks and turn once the print is read
// here (gen.ok: before, the scan's own stay); the film and paper. The
// maps as they are now -> a promise, settled once they are in
function scanSync() {
  return scanChange({
    op: "sync",
    frames: frames.map((f) => ({
      n: f.n,
      decision: dec[f.n],
      ppi: ppiOf(f.n),
      peek: peekOf(f.n),
      dust: dustOf(f.n),
      detail: nrOf(f.n),
      print: gen.ok ? { name: nm[f.n], cmyd: kOf(f.n), rotate: turnOf(f.n) } : undefined,
    })),
    film,
  });
}
// a new job's frames are the scan's: an entry of a number the job has
// no more (a merge, a re-detect) goes, unless it holds a file's record
function scanPrune() {
  scanChange({ op: "prune", keep: frames.map((f) => f.n) });
}
// the scan written whole (library.js scanWrite: one chain per scan, the
// object as it is at the write, never over a broken or newer scan.json),
// only by the controlling page, one write at a time. A change made while
// a write is on its way goes in the next one, which starts once that
// write is through (the library says so: no timer); a change with none
// on its way, once the code making it has run (a microtask: one click's
// changes in one write). A burst of clicks is so at most two writes, at
// the library's own pace. -> a promise of true once a write holding
// every change made before the call is through (false: none, or it
// failed: said)
let scanDue = null,
  // the write on its way (its promise), else null
  scanWriting = null;
function scanSave() {
  if (!scan || !ctl()) return Promise.resolve(false);
  if (scanDue && scanDue.scan !== scan) scanFlush();
  if (!scanDue) {
    let y;
    const d = (scanDue = { id: scanAt, scan, p: new Promise((r) => (y = r)), y });
    (scanWriting || Promise.resolve()).then(() => scanDue === d && scanFlush());
  }
  return scanDue.p;
}
// the waiting write on its way now (review(): before another scan opens
// or the scan is read back; the page going) -> a promise of true once
// every change made before the call is written: the waiting write's, else
// the one already on its way (none: at once)
function scanFlush() {
  const d = scanDue;
  if (!d) return scanWriting || Promise.resolve(true);
  scanDue = null;
  // another page took control meanwhile: its scan.json, not this one's
  if (!ctl()) {
    d.y(false);
    return d.p;
  }
  scanWriting = d.p;
  d.p.then(() => scanWriting === d.p && (scanWriting = null));
  // every change made before (queued: scanQ), the page's maps last, in
  // the scan first; still the controlling page then
  (d.scan === scan ? scanSync() : scanQ).then(() => {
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
// the scan's scan.json read from the library (after a reload: once the
// library's permission is allowed again, libReady) -> true once open,
// else why said
async function scanOpen(s) {
  await libReady();
  if (s !== cur) return false;
  let r;
  try {
    if (!libWritable()) throw new Error("no library open for writing (card C)");
    if (!ftVersion) ftVersion = await ft("version");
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
  scan = r.scan;
  scanAt = s;
  return true;
}
// the scan's decisions, settings and print onto the page and the engine:
// the edits find their frames again by number
async function edits() {
  const s = cur,
    sc = scan;
  if (!sc) return;
  // read by the engine (scanDecode); another scan opened meanwhile has
  // its own
  const r = await scanDecode();
  if (!r || s !== cur || scan !== sc) return;
  dec = r.dec;
  fppi = r.ppi;
  fpeek = r.peek;
  dusts = r.dust;
  nrs = r.detail;
  try {
    await printFrom(sc);
  } catch (e) {
    // a stock this engine does not know: its own default negative
    st("print: " + e.message, 1);
    await ft("printNew", (ems.find((x) => x.mode === "negative") || ems[0]).id);
  }
  if (s !== cur) return;
  await printSync();
  await filmCtrls();
}
// the scan's written frames (frames[].raw: landed; by the task that
// wrote each, ledDone, keyed boot.id) and those whose last DNG failed
// (frames[].failed: on retry while still confirmed, ledFailed:
// recoverQueue does not queue them); one with neither (a scan cut off)
// is queued again
const ledDone = new Map(),
  ledFailed = new Set();
const taskKey = (boot, id) => (boot || 0) + "." + id;
function ledgerDone(key, n) {
  if (!ledDone.has(key)) ledDone.set(key, new Set());
  ledDone.get(key).add(n);
}
// (read by the engine, scanDecode: ledger [boot, task, n], failed, landed
// ascending) -> a promise, settled once they are the open scan's
async function scanLanded() {
  const sc = scan,
    r = await scanDecode();
  if (!r || scan !== sc) return;
  ledDone.clear();
  ledFailed.clear();
  for (const [boot, task, n] of r.ledger) ledgerDone(taskKey(boot, task), n);
  for (const n of r.failed) {
    ledFailed.add(n);
    failed.add(n);
  }
  landed = r.landed;
}
// a frame's DNG failed (dropped, or its window's data failed before it
// opened): frames[].failed in the writer's own scan (q.s; none once
// another opened), the frame on retry (an older raw stays)
function scanFailed(q, n, why) {
  if (!scan || scanAt !== q.s) return;
  scanChange({ op: "failed", n, why: String(why || "failed") });
  scanSave();
}
