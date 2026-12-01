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
// frame n's entry in the scan, made when missing (a frame first sealed,
// drawn or split); scan.frames by number
function scanFrame(n) {
  let e = scan.frames.find((f) => f.n === n);
  if (!e) {
    e = {
      n,
      decision: "pending",
      ppi: null,
      peek: null,
      name: "",
      emulsion: null,
      cmyd: [0, 0, 0, 0],
      rotate: 0,
      dust: false,
      // the noise reduction every JPEG takes (libft ft_share_detail)
      detail: { nr_sensor: 1, nr_chroma: 2, nr_grain: 0, sharpen: 0 },
      focus: null,
      raw: null,
      failed: null,
      out: null,
    };
    scan.frames.push(e);
    scan.frames.sort((a, b) => a.n - b.n);
  }
  return e;
}
// the page's maps into the scan: each frame's decision, resolution,
// peek and dust removal; its name, clicks and turn once the print is read
// here (gen.ok: before, the scan's own stay); the film and paper
function scanSync() {
  for (const f of frames) {
    const e = scanFrame(f.n);
    e.decision = dec[f.n] || "pending";
    e.ppi = ppiOf(f.n) || null;
    e.peek = peekOf(f.n);
    e.dust = dustOf(f.n);
    e.detail = Object.assign({}, nrOf(f.n));
    if (gen.ok) {
      e.name = nm[f.n] || "";
      e.cmyd = kOf(f.n).slice();
      e.rotate = turnOf(f.n);
    }
  }
  if (film) {
    scan.stock = film.emulsion;
    scan.look = film.paper;
  }
}
// a new job's frames are the scan's: an entry of a number the job has
// no more (a merge, a re-detect) goes, unless it holds a file's record
function scanPrune() {
  const ns = new Set(frames.map((f) => f.n));
  scan.frames = scan.frames.filter((e) => ns.has(e.n) || e.raw || e.out || e.failed !== null);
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
  if (d.scan === scan) scanSync();
  scanWriting = d.p;
  d.p.then(() => scanWriting === d.p && (scanWriting = null));
  scanWrite(d.id, d.scan).then(
    () => d.y(true),
    (e) => {
      st(e.message, 1);
      d.y(false);
    },
  );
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
  const s = cur;
  if (!scan) return;
  dec = {};
  fppi = {};
  fpeek = {};
  dusts = {};
  nrs = {};
  for (const f of scan.frames) {
    dec[f.n] = f.decision;
    if (f.ppi !== null) fppi[f.n] = f.ppi;
    if (f.peek !== null) fpeek[f.n] = f.peek;
    if (f.dust) dusts[f.n] = true;
    nrs[f.n] = Object.assign({}, f.detail);
  }
  try {
    await printFrom(scan);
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
function scanLanded() {
  ledDone.clear();
  ledFailed.clear();
  landed = [];
  for (const f of scan.frames) {
    if (f.raw) ledgerDone(taskKey(f.raw.boot, f.raw.task), f.n);
    if (f.failed !== null) {
      ledFailed.add(f.n);
      failed.add(f.n);
    } else if (f.raw) landed.push(f.n);
  }
  landed.sort((a, b) => a - b);
}
// a frame's DNG failed (dropped, or its window's data failed before it
// opened): frames[].failed in the writer's own scan (q.s; none once
// another opened), the frame on retry (an older raw stays)
function scanFailed(q, n, why) {
  if (!scan || scanAt !== q.s) return;
  scanFrame(n).failed = String(why || "failed");
  scanSave();
}
