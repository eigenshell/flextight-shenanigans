// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let openScan = null,
  openScanId = "",
  scanOpened = Promise.resolve(false),
  film = null,
  libftVersion = "";
let lastScanStep = Promise.resolve(null);
const scanRule = (call, facts) => ft("scanRules", call, JSON.stringify(facts));
const factsByScan = new WeakMap(),
  libraryByScan = new WeakMap();
const isOpenFromThisLibrary = async (id) =>
  !!openScan && openScanId === id && isSameLibrary(libraryByScan.get(openScan), lib.dir);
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
  const scanId = openScanId;
  return scanStep(async (sc) => {
    const r = await ft("scanChange", sc.frames, { ...(await changeOrItsPromise), new_frame_paper: sc.paper });
    sc.frames = r.frames;
    if (r.film) {
      const facts = await scanRule("facts", { scan: { ...sc, emulsion: r.emulsion } }),
        isOtherFilmOrPaper = r.emulsion !== sc.emulsion || (r.paper || "") !== (sc.paper || "");
      sc.emulsion = r.emulsion;
      sc.paper = r.paper;
      factsByScan.set(sc, facts);
      if (isOtherFilmOrPaper && sc === openScan) scanLogSettingChanged(openScanId);
    }
    return r;
  }).catch((e) => {
    st(textForUser(e, SCAN_CHANGE_NOT_KEPT), e, scanId);
    return null;
  });
}
function scanDecode() {
  const scanId = openScanId;
  return scanStep(async (sc) => {
    const r = await ft("scanDecode", sc.frames);
    return openScan === sc ? r : null;
  }).catch((e) => {
    st(textForUser(e, "the scan's frames could not be read: reload the page"), e, scanId);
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
    fastest: frameFastestOverride,
    dust: Object.fromEntries(frames.map((f) => [f.n, dustOf(f.n)])),
    detail: nrs,
    print: printEditGenerations.isPrintRead ? { name: nm, cmyd: kk, tone: tones, rotate: turns, paper: framePapers } : undefined,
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
    scanWrite(d.id, d.scan, false, libraryByScan.get(d.scan)).then(
      () => d.y(true),
      (e) => {
        st(textForUser(e, SCAN_CHANGE_NOT_KEPT), e, d.id);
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
let scanIdBeingClosed = "";
async function closeTheLastScanAfterItsPendingSave() {
  scanIdBeingClosed = openScanId;
  await scanFlush();
  scanIdBeingClosed = "";
  openScan = null;
  openScanId = "";
  reviewSlimSync();
}
const reviewSlim = () => !!openScan && (!openScan.jpeg || canDevelop === false);
const reviewSlimSync = () => $("rv").classList.toggle("slim", reviewSlim());
async function scanOpen(s, isTaskListRead) {
  await libReady();
  if (s !== cur) return false;
  const openedByIdBeforeTheLibraryCouldBeRead = libReadable() && libIdOpened !== s;
  if (openedByIdBeforeTheLibraryCouldBeRead) {
    route();
    return false;
  }
  const { dir } = lib;
  let r;
  try {
    if (!libWritable()) throw new Error("no library open for writing (the Library card)");
    if (!libftVersion) libftVersion = await ft("version");
    r = await scanRead(s, dir);
    if (r.state === "ok") r.facts = await scanRule("facts", { scan: r.scan });
  } catch (e) {
    const said = await scanInWords(s);
    if (s === cur) st("scan " + said + ": " + (e.name === "NotFoundError" ? "not in the library" : libErr(e)), 1);
    return false;
  }
  if (s !== cur) return false;
  if (r.state !== "ok") {
    const said = await scanInWords(s);
    if (s === cur) st("scan " + said + ": " + r.state + ": " + r.why + ": not opened (nothing written)", 1);
    return false;
  }
  factsByScan.set(r.scan, r.facts);
  libraryByScan.set(r.scan, dir);
  await developAsk();
  if (s !== cur || !ctl()) return false;
  const isOtherFilm = isTaskListRead && mayOtherFilmBeInTheHolder(s, lastQ.tasks);
  openScan = r.scan;
  openScanId = s;
  scanLogStartOnOpening(s, r.scan, dir);
  reviewSlimSync();
  undecidedForOtherFilm = "";
  waitForTheTaskList = isTaskListRead ? null : { isRecoverHeld: false };
  if (isOtherFilm || idsToUndecideOnceOpened().has(s))
    if ((await undecideAsItOpens(s, dir)) && isOtherFilm) undecidedForOtherFilm = s;
  return s === cur;
}
async function edits() {
  const s = cur,
    sc = openScan;
  if (!sc) return;
  const r = await scanDecode();
  if (!r || s !== cur || openScan !== sc) return;
  dec = r.dec;
  for (const f of sc.frames) if (!fitsTheFolder(f.n) && !f.raw && dec[f.n] === "confirmed") dec[f.n] = "pending";
  framePpiOverride = r.ppi;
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
  framesRecordedAsFailed = new Set();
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
  framesRecordedAsFailed.clear();
  for (const [boot, task, n] of r.ledger) recordFrameWrittenByTask(taskKey(boot, task), n);
  for (const n of r.failed) {
    framesRecordedAsFailed.add(n);
    framesToRetry.add(n);
  }
  framesWithDngInLibrary = r.landed;
}
const STOPPED = "stopped";
function leaveToRetry(numbers, why) {
  for (const n of numbers) {
    const isScannedOnce = framesWithDngInLibrary.includes(n);
    if (dec[n] !== "confirmed" || (isScannedOnce && !rescan.has(n))) continue;
    framesToRetry.add(n);
    if (isScannedOnce || !why) continue;
    framesRecordedAsFailed.add(n);
    scanChange({ op: "failed", n, why });
  }
  scanSave();
}
function recordNoLongerFailed(n) {
  if (!framesRecordedAsFailed.delete(n)) return;
  scanChange({ op: "failed", n, why: null }).then(jobs);
  scanSave();
}
function scanFailed(q, n, why) {
  if (!openScan || openScanId !== q.s) return;
  scanChange({ op: "failed", n, why: String(why || "failed") });
  scanSave();
}
