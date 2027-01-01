// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const LAST_FRAME_OF_A_FOLDER = 99;
const FOLDER_IS_FULL = "a folder holds 99 frames";
const fitsTheFolder = (n) => n <= LAST_FRAME_OF_A_FOLDER;
const LABEL_THE_SCAN_SERVER_TAKES = /^[\w-][\w.-]{0,62}$/;
const whyNothingCanBeAdded = ({ id, firstFrame }) =>
  !LABEL_THE_SCAN_SERVER_TAKES.test(id)
    ? "the scan server only takes folder names of up to 53 letters, digits, dots, _ and -"
    : fitsTheFolder(firstFrame) ? "" : FOLDER_IS_FULL;
const whyItDoesNotFitTheFolder = (n) => frameSaid(n) + ": " + FOLDER_IS_FULL + ": press New scan";
function sayUnlessItFitsTheFolder(n) {
  if (!fitsTheFolder(n)) st(whyItDoesNotFitTheFolder(n), 1);
  return fitsTheFolder(n);
}

let startingScan = false;
let idBeingStarted = "";
let hashOfTheReview = "";
const isReviewOnTheScreen = () => !!cur && location.hash === hashOfTheReview;
const mayQueueFrames = () => !startingScan && !!cur && openScanId === cur;
const workUnderWay = new Map();
function untilDone(work, said, scanId = openScanId) {
  const over = () => {
    workUnderWay.delete(work);
    addButtonShow();
  };
  workUnderWay.set(work, { said, scanId });
  work.then(over, over);
  addButtonShow();
  return work;
}
const A_SCAN_IS_STARTING = "a scan is starting",
  SAVING = "this page is still saving a frame",
  DEVELOPING = "this page is still developing a frame";
const folderByStrip = new Map();
async function folderRead(strip) {
  folderByStrip.set(strip, (await libPlace(strip)).folder);
  addButtonShow();
}
function scannerBusyWith(t) {
  const strip = t.strip || cur;
  if (strip === cur) return "the scanner is busy: " + what(t);
  if (!folderByStrip.has(strip)) {
    folderByStrip.set(strip, "another scan");
    folderRead(strip).catch((e) => logSay("library", "scans/" + strip + ": " + libErr(e), strip));
  }
  return "the scanner is busy: " + (t.kind === "preview" ? "preview" : "a scan") + " of " + folderByStrip.get(strip);
}
function scanBusy() {
  const live = [...lastQ.tasks, ...(cur ? stripTasksById.values() : [])].find((t) => !t.closed && !ended(t.state));
  if (live) return scannerBusyWith(live);
  if (writersByWindowTask.size) return SAVING;
  const [work] = workUnderWay.values();
  return work ? work.said : "";
}

const endedWithNothingToSaveKey = (boot, taskId) => "endedWithNothingToSave:" + taskKey(boot, taskId);
const reviewTookOutTheStoredFramesOf = (id) => openScanId === id && stripWhoseReviewHandlesItsQueue === id;
const newestPreviewOf = (tasks) =>
  tasks.filter((t) => t.kind === "preview").reduce((a, b) => (a && a.id > b.id ? a : b), null);
function whyThePreviewIsNotSaved(latest, { tasks, boot }) {
  if (!latest) return "";
  const task = !latest.isDetected && newestPreviewOf(tasks.filter((t) => t.strip === latest.id)),
    isPreviewLeft = !!task && task.state === "done" && !ss(endedWithNothingToSaveKey(boot, task.id)),
    isFrameLeft = latest.hasStoredFrames && !reviewTookOutTheStoredFramesOf(latest.id);
  return isPreviewLeft || isFrameLeft ? "preview " + latest.preview + " is not saved yet: open the scan first" : "";
}
async function whatIsSavedOf(record) {
  if (!record) return null;
  const { id, preview, scan } = record,
    written = scan.frames.filter((f) => f.raw).map((f) => f.n),
    saved = { id, preview, isDetected: !!scan.detected, hasStoredFrames: false };
  for (const [name] of await SD.wholes(id))
    if (((await windowFrames(name)) || []).some((n) => !written.includes(n))) saved.hasStoredFrames = true;
  return saved;
}
function latestAsTheReviewHoldsIt() {
  const { latest } = addTarget;
  return latest && openScan && openScanId === latest.id ? { ...latest, isDetected: !!openScan.detected } : latest;
}
let addTarget = {},
  addTargetAsked = addTarget;
async function addTargetRead(folder) {
  const target = (addTargetAsked = { folder, why: "no scan to add to" });
  if (folder && libReadable())
    try {
      const next = await libNextPreview(folder);
      target.latest = await whatIsSavedOf(next.latest);
      target.isThere = true;
      target.why = whyNothingCanBeAdded(next);
    } catch (e) {
      target.why = e.name === "NotFoundError" ? folder + " is no longer in the library" : libErr(e);
    }
  if (addTargetAsked !== target) return;
  addTarget = target;
  addButtonShow();
}
const NO_CONTROL = "another device controls the scanner (Take over)";
function whyAddScanIsOff() {
  if (startingScan) return A_SCAN_IS_STARTING;
  if (!outReady()) return "no library open for writing (the Library card)";
  if (!ctl()) return NO_CONTROL;
  return scanBusy() ||
    (isReviewOnTheScreen() && mayQueueFrames() && stripWhoseReviewHandlesItsQueue === cur ? "" : "no scan is open") ||
    addTarget.why ||
    (frames.some((f) => !fitsTheFolder(f.n + 1)) ? FOLDER_IS_FULL : "") ||
    whyThePreviewIsNotSaved(latestAsTheReviewHoldsIt(), lastQ);
}
const STAY_WHILE_SCANNING = "scanning: stop it or wait until it is done";
function scanNotToLeave() {
  const isWaitingForPermission = libPermissionClickWait && lib.permission !== "granted";
  if (!ctl() || startingScan || isWaitingForPermission || lastQ.is_park_failed || eventStream?.readyState !== EventSource.OPEN) return "";
  const live = lastQ.tasks.find((t) => !ended(t.state) && t.strip !== DF_STRIP &&
    !stripTasksById.get(t.id)?.stopPressed && scanFolderKnownOf(t.strip) !== folderOfTheReviewNotOpened);
  if (live) return live.strip;
  return isScanAboutToStart() ? openScanId : "";
}
async function addressOfTheScanNotToLeave() {
  const id = scanNotToLeave();
  return id && "#s=" + encodeURIComponent((await libPlace(id).catch(() => ({ folder: id }))).folder);
}
async function isSentBackToTheScanNotToLeave() {
  const address = await addressOfTheScanNotToLeave();
  if (!address || location.hash === address) return false;
  const isItsReviewShown = hashOfTheReview === address && $("rv").style.display === "block";
  if (isItsReviewShown) {
    history.pushState(null, "", address);
    st(STAY_WHILE_SCANNING, 1);
  } else location.hash = address;
  return true;
}
function waysOutShow() {
  const why = scanNotToLeave() ? STAY_WHILE_SCANNING : "";
  for (const link of document.querySelectorAll("[data-leads-to]")) {
    if (why) link.removeAttribute("href");
    else link.setAttribute("href", link.dataset.leadsTo);
    link.classList.toggle("greyed", !!why);
    link.title = why;
  }
}
function addButtonShow() {
  const why = whyAddScanIsOff();
  $("add").disabled = !!why;
  $("add").title = why;
  waysOutShow();
  retryButtonsShow();
  unfinishedWorkTell();
}

const undecideInTheOpenRecord = () =>
  scanStep(async (sc) => {
    const left = await libRule("leave", { scan: sc }),
      numbers = framesUndecided(sc.frames, left.scan.frames);
    sc.frames = left.scan.frames;
    return numbers;
  });
async function undecideInTheReview(id) {
  if (!(await scanSync())) throw new Error(SCAN_CHANGE_NOT_KEPT);
  const opened = openScan,
    openedId = openScanId,
    numbers = (await undecideInTheOpenRecord()) || [],
    isChanged = numbers.length > 0;
  if (openScan)
    for (const f of openScan.frames)
      if (f.decision === "pending" && dec[f.n] === "confirmed") {
        dec[f.n] = "pending";
        framesToRetry.delete(f.n);
        framesRecordedAsFailed.delete(f.n);
      }
  if (!isChanged || (await scanSave())) {
    framesUndecidedSay(openedId, opened, numbers, "undecideInTheReview");
    return isChanged;
  }
  await scanWriteQueues.get(id);
  throw new Error(SCAN_CHANGE_NOT_KEPT);
}
const nullUnlessInTheLibrary = (read) =>
  read.catch((e) => {
    if (/^(NotFound|TypeMismatch|Type)Error$/.test(e.name)) return null;
    throw e;
  });
async function undecideOnDiskOrOnceOpened(id) {
  await scanFlush();
  const read = await nullUnlessInTheLibrary(scanReadAfterItsWrites(id));
  if (!read) return "";
  if (read.state !== "ok") {
    keepToUndecideOnceOpened(id);
    return read.why;
  }
  const left = await libRule("leave", { scan: read.scan });
  if (left.changed) {
    await scanWrite(id, left.scan);
    framesUndecidedSay(id, left.scan, framesUndecided(read.scan.frames, left.scan.frames), "undecideOnDiskOrOnceOpened");
  } else forgetToUndecide(id);
  return "";
}
async function undecideTheScansLeft(strips) {
  const last = ls("last"),
    latest = last && (await nullUnlessInTheLibrary(libLatest(last))),
    left = new Set(strips);
  if (latest) {
    left.add(latest.id);
    latest.newerUnread.forEach(keepToUndecideOnceOpened);
  }
  if ((await isOpenFromThisLibrary(openScanId)) && (await nullUnlessInTheLibrary(scanRead(openScanId)))) {
    left.add(openScanId);
    await undecideInTheReview(openScanId);
  }
  for (const id of left)
    await undecideOnDiskOrOnceOpened(id).catch((e) => {
      const isOneOfTheScansInUse = id === openScanId || (latest && id === latest.id);
      if (isOneOfTheScansInUse) throw e;
      keepToUndecideOnceOpened(id);
    });
}
async function tasksOfTheFreeScanner() {
  if (!ctl()) throw new Error(NO_CONTROL);
  const queue = await api("/api/tasks"),
    live = queue.tasks.find((t) => !ended(t.state));
  if (live) await folderRead(live.strip);
  const busy = live ? scannerBusyWith(live) : scanBusy();
  if (busy) throw new Error(busy);
  return queue;
}
const SERVER_DID_NOT_ANSWER = "the scan server did not answer: the scanner may have started this preview. Reload the page to see it";
let previewWithoutAnAnswer = "";
async function postPreviewUnlessTheAnswerWasLost(id, holder) {
  try {
    await postPreview(id, holder);
  } catch (e) {
    const wasRefused = !(e instanceof TypeError);
    if (wasRefused) throw e;
    const queue = await api("/api/tasks").catch(() => null);
    if (!queue) previewWithoutAnAnswer = id;
    else if (!queue.tasks.some((t) => t.strip === id && t.kind === "preview")) throw e;
  }
}
function showTheFramesOfTheReview() {
  if (!mayQueueFrames()) return;
  drawMarks();
  jobs();
  if (frame(sel)) stateCtrls(sel);
}
async function recordReplace({ id }, scan, dir) {
  const old = await scanReadAfterItsWrites(id);
  if (old.state !== "ok") throw new Error(old.why);
  stripWhoseReviewHandlesItsQueue = "";
  await scanWrite(id, scan, false, dir, { created: old.scan.created, text: scanAsText(scan) });
  return { undo: () => scanWrite(id, old.scan, false, dir, { created: scan.created, text: scanAsText(old.scan) }) };
}
async function startScan(addToOrNull, { holder, whyNoHolder = "pick a holder", emulsion, jpeg }) {
  const adding = addToOrNull && actionTaken("preview.added", { holder, film: emulsion, paper: framesStartOnPaper(emulsion), jpeg });
  const refused = startingScan ? A_SCAN_IS_STARTING : isScanAboutToStart() ? SCAN_IS_ABOUT_TO_START : "";
  if (refused) {
    if (adding) adding.notDone({ refused });
    return st(refused, 1);
  }
  startingScan = true;
  idBeingStarted = "";
  addButtonShow();
  if (addToOrNull) st("starting the preview");
  const hashAtThePress = location.hash,
    handledBefore = stripWhoseReviewHandlesItsQueue,
    { dir } = lib;
  let made = null,
    emptied = null,
    replacementOrNull = null,
    notRemoved = "",
    from;
  try {
    if (adding) from = (await libPlace(addToOrNull)).preview;
    await decisionQueue;
    await queueChangesInTurn;
    if (!(await claimToStartAScan())) throw new Error(NO_CONTROL);
    if (!holder) throw new Error(whyNoHolder);
    const queue = await tasksOfTheFreeScanner();
    await scanFlush();
    const folder = addToOrNull && (await libPlace(addToOrNull)).folder;
    if (folder && openScanId === addToOrNull) emptied = await emptyPreviewLeftOrNull();
    const next = folder ? await libNextPreview(folder, emptied) : await libNewFolder(today());
    if (folder) {
      const why = whyNothingCanBeAdded(next);
      if (why) throw new Error(why + ": press New scan");
      const unsaved = !emptied && whyThePreviewIsNotSaved(await whatIsSavedOf(next.latest), queue);
      if (unsaved) throw new Error(unsaved);
    }
    await undecideTheScansLeft(queue.tasks.map((t) => t.strip));
    const scan = await scanNew(framesStartAtPpi(), holder, emulsion, jpeg, next.firstFrame);
    await papersRead();
    scan.paper = framesStartOnPaper(emulsion);
    if (emptied && emptied.id === next.id) replacementOrNull = await recordReplace(next, scan, dir);
    else await scanWrite(next.id, scan, true, dir);
    scanLogStart(next.id, !addToOrNull, dir);
    scanLogStartBlock(next.id, scan, dir);
    made = next;
    idBeingStarted = next.id;
    await redo(next.id, "strip");
    await tasksOfTheFreeScanner();
    if (location.hash !== hashAtThePress || !(await isSameLibrary(lib.dir, dir))) throw new Error("another screen or library was opened: the scan was not started");
    await postPreviewUnlessTheAnswerWasLost(next.id, holder);
    if (adding) adding.done({ from, to: next.preview });
    made = null;
    if (!addToOrNull) emptied = await emptyPreviewLeftOrNull();
    if (emptied) {
      if (!addToOrNull) await closeTheLastScanAfterItsPendingSave();
      notRemoved = await emptyPreviewRemove(emptied, addToOrNull ? next : null);
    }
    cur = next.id;
    scanWhoseLogStartedWithIt = next.id;
    st(notRemoved, notRemoved ? 1 : undefined);
    const hash = "s=" + encodeURIComponent(next.folder);
    if (location.hash.slice(1) === hash) route();
    else location.hash = hash;
  } catch (e) {
    let said = textForUser(e, "the scan could not be started: try again");
    if (made) {
      const startFailedSay = () => scanLog(made.id, "scan.start_failed", { why: (e && e.message) || String(e) });
      if (addToOrNull) startFailedSay();
      const remove = () => {
        idBeingStarted = "";
        return replacementOrNull ? replacementOrNull.undo() : libRemoveNewRecord(dir, made, !addToOrNull);
      };
      await (addToOrNull ? remove() : scanLogDiscardAnd(remove, made.folder, dir)).catch((left) => {
        if (!addToOrNull) startFailedSay();
        scanNotDeletedSay(made.id, left, dir, { file: made.record });
        said += "; " + made.folder + "/" + made.record + " could not be removed: " + libErr(left);
      });
    }
    if (addToOrNull && cur === addToOrNull) stripWhoseReviewHandlesItsQueue = handledBefore;
    if (adding) adding.notDone({ from, to: made ? made.preview : undefined, refused: said });
    st(said, e, addToOrNull ? made?.id : NO_SCAN_LOG);
  } finally {
    startingScan = false;
    addButtonShow();
    showTheFramesOfTheReview();
  }
}
function reviewIsOpened(id) {
  const isOpened = openScanId === id || cur === id;
  if (isOpened && !startingScan) idBeingStarted = "";
}
async function scanFromLanding() {
  const select = $("holder"),
    [picked] = select.selectedOptions;
  $("scan").disabled = true;
  try {
    await developAsk();
    await startScan(null, { holder: select.value, whyNoHolder: picked && picked.textContent, emulsion: $("em").value, jpeg: !skipDevelopment() });
  } finally {
    outEnableScanWhenReady();
  }
}
function addScanFromReview() {
  if (!isReviewOnTheScreen()) return;
  const { holder, emulsion } = openScan;
  return startScan(cur, { holder: holder.choice, emulsion, jpeg: !skipDevelopment() });
}
function mayOtherFilmBeInTheHolder(id, tasks) {
  const newest = newestPreviewOf(tasks);
  return !!newest && newest.strip !== id;
}
const TASK_LIST_NOT_READ = "the scan server's task list could not be read: nothing is scanned until it is";
const WAITS_FOR_THE_TASK_LIST_MS = [1000, 2000, 5000];
let waitForTheTaskList = null;
async function goOnOnceTheTaskListIsRead(id, touched) {
  const wait = waitForTheTaskList,
    isOver = () => waitForTheTaskList !== wait || openScanId !== id || cur !== id || !ctl();
  await maybeStart();
  let queue = null;
  for (let failures = 0; !queue; failures++) {
    await retryPause(failures, WAITS_FOR_THE_TASK_LIST_MS).p;
    if (isOver()) return;
    queue = await api("/api/tasks").catch(() => null);
  }
  if (isOver()) return;
  if (mayOtherFilmBeInTheHolder(id, queue.tasks)) {
    keepToUndecideOnceOpened(id);
    const isChanged = await undecideInTheReview(id);
    if (isOver()) return;
    if (isChanged) undecidedForOtherFilm = id;
    showTheFramesOfTheReview();
  }
  waitForTheTaskList = null;
  if ($("rst").textContent === TASK_LIST_NOT_READ) st("");
  if (wait.isRecoverHeld) await load();
  else {
    await onQueue(queue);
    await spoolSweep(id, await winFiles(id), openScan).catch(() => {});
  }
  if (cur !== id) return;
  await recoverQueueThenSayOtherFilm(id, touched);
  if (cur === id) maybeStart();
}
const OTHER_FILM_MAY_BE_IN = "another film may be in the holder: the frames not scanned yet are undecided again";
let undecidedForOtherFilm = "";
async function undecideAsItOpens(id, dir) {
  const opened = openScan;
  keepToUndecideOnceOpened(id);
  try {
    const numbers = (await undecideInTheOpenRecord()) || [],
      isChanged = numbers.length > 0;
    if (isChanged) {
      await scanWrite(id, opened, false, dir);
      framesUndecidedSay(id, opened, numbers, "undecideAsItOpens", dir);
    } else forgetToUndecide(id);
    return isChanged;
  } catch (e) {
    st(textForUser(e, SCAN_CHANGE_NOT_KEPT), 1);
    return false;
  }
}
$("scan").onclick = scanFromLanding;
$("add").onclick = addScanFromReview;
