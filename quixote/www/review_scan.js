// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let openScan = null,
  openScanId = "",
  scanOpened = Promise.resolve(false),
  film = null,
  libftVersion = "";
let lastScanStep = Promise.resolve(null);
const scanRule = (call, facts) => ft("scanRules", call, JSON.stringify(facts));
const factsByScan = new WeakMap();
const NOTHING_KNOWN_BEFORE_THE_ENGINE_ANSWERS = { holder: "", emulsion: "", film: "" };
let factsWithoutScan = NOTHING_KNOWN_BEFORE_THE_ENGINE_ANSWERS;
const scanFacts = () => (openScan ? factsByScan.get(openScan) : factsWithoutScan);
async function scanFactsWithoutScanRead() {
  if (factsWithoutScan !== NOTHING_KNOWN_BEFORE_THE_ENGINE_ANSWERS) return;
  try {
    factsWithoutScan = await scanRule("facts", { scan: null });
  } catch (e) {
    st(textForUser(e, "the film choices could not load: reload the page"), 1);
  }
}
const SCAN_CHANGE_NOT_KEPT = "the change to this scan could not be saved: reload the page";
function scanStep(run) {
  const sc = openScan;
  if (!sc) return Promise.resolve(null);
  const p = lastScanStep.then(() => run(sc));
  lastScanStep = p.catch(() => null);
  return p;
}
function scanChange(changeOrItsPromise) {
  return scanStep(async (sc) => {
    const r = await ft("scanChange", sc.frames, await changeOrItsPromise);
    sc.frames = r.frames;
    if (r.film) {
      const facts = await scanRule("facts", { scan: { ...sc, emulsion: r.emulsion } });
      sc.emulsion = r.emulsion;
      sc.paper = r.paper;
      factsByScan.set(sc, facts);
    }
    return r;
  }).catch((e) => {
    st(textForUser(e, SCAN_CHANGE_NOT_KEPT), 1);
    return null;
  });
}
function scanDecode() {
  return scanStep(async (sc) => {
    const r = await ft("scanDecode", sc.frames);
    return openScan === sc ? r : null;
  }).catch((e) => {
    st(textForUser(e, "the scan's frames could not be read: reload the page"), 1);
    return null;
  });
}
function scanSync() {
  for (const f of frames)
    if (!started(f) && dmaxOff(ppiOf(f.n))) frameFastestOverride[f.n] = 1;
  const change = scanRule("sync", {
    frames: frames.map((f) => f.n),
    decision: dec,
    scan_ppi: openScan ? openScan.ppi : 0,
    ppi: framePpiOverride,
    focus_probe: frameProbeOverride,
    focus_probe_on: probeOn() ? 1 : 0,
    fastest: frameFastestOverride,
    dust: dusts,
    detail: nrs,
    print: printEditGenerations.isPrintRead ? { name: nm, cmyd: kk, rotate: turns } : undefined,
    film,
  });
  change.catch(() => null);
  return scanChange(change);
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
        st(textForUser(e, SCAN_CHANGE_NOT_KEPT), 1);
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
  reviewSlimSync();
}
const reviewSlim = () => !!openScan && (!openScan.jpeg || canDevelop === false);
const reviewSlimSync = () => $("rv").classList.toggle("slim", reviewSlim());
async function scanOpen(s) {
  await libReady();
  if (s !== cur) return false;
  let r;
  try {
    if (!libWritable()) throw new Error("no library open for writing (the Library card)");
    if (!libftVersion) libftVersion = await ft("version");
    r = await scanRead(s);
    if (r.state === "ok") r.facts = await scanRule("facts", { scan: r.scan });
  } catch (e) {
    st("scan " + s + ": " + (e.name === "NotFoundError" ? "not in the library" : libErr(e)), 1);
    return false;
  }
  if (s !== cur) return false;
  if (r.state !== "ok") {
    st("scan " + s + ": " + r.state + ": " + r.why + ": not opened (nothing written)", 1);
    return false;
  }
  factsByScan.set(r.scan, r.facts);
  await developAsk();
  if (s !== cur) return false;
  openScan = r.scan;
  openScanId = s;
  reviewSlimSync();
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
  dusts = r.dust;
  nrs = r.detail;
  const opened = await printOpen(sc);
  if (opened.why) st("print: " + opened.why, 1);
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
