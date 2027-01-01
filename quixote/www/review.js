// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function review(s) {
  if (!$("live")) {
    const st_ = document.createElement("style");
    st_.textContent = REVIEW_CSS;
    document.head.append(st_);
    $("rv").innerHTML = REVIEW_HTML;
    wire();
  }
  fitWork();
  stripWhoseReviewHandlesItsQueue = "";
  waitForTheTaskList = null;
  addTarget = addTargetAsked = {};
  addButtonShow();
  const opened = holdWritersFromNowOnUntilTheScanIsRead();
  await closeTheLastScanAfterItsPendingSave();
  await scanFactsWithoutScanRead();
  film = null;
  framesWrittenByTask.clear();
  framesRecordedAsFailed.clear();
  frames = [];
  firstFrameOfThePreviewShown = 0;
  recordWatchedOrNull = null;
  undo = { up: [], re: [] };
  dec = {};
  framePpiOverride = {};
  frameFastestOverride = {};
  dusts = {};
  nrs = {};
  framesWithDngInLibrary = [];
  sel = 0;
  kk = {};
  tones = {};
  turns = {};
  framePapers = {};
  nm = {};
  printEditGenerations = noPrintEdits();
  scanning.clear();
  stripTasksById.clear();
  framesToRetry.clear();
  task = null;
  rescan.clear();
  windowsScannedWhole.clear();
  pvOk = 0;
  pvSay("another scan opened");
  pvImg = null;
  bigPrint = null;
  bcClear();
  preDrop();
  invReset();
  stopWritersKeepingTheBrowsersCopies("another scan opened");
  lastWordByFrame.clear();
  whiteSaidByFrame.clear();
  writerFinishedByKey.clear();
  if ($("qsw")) $("qsw").textContent = "";
  streamedPreview = { begun: 0, pend: [], at: 0, grid: 0, dead: 0, id: s };
  pickNextSealedFrame = 0;
  scanHasPageJob = 0;
  jobWaitsForPreviewEnd = 0;
  panelEmpty();
  drawMarks();
  $("jobs").innerHTML = "";
  $("pb").style.width = "0";
  $("again").hidden = $("againholder").hidden = true;
  drawBig();
  const touched = qTouch,
    snapOrNull = await api("/api/tasks").catch(() => null);
  if (snapOrNull && !staleQ(snapOrNull)) queueIsSeen(snapOrNull);
  if (!ctl()) {
    opened(false);
    return viewer(snapOrNull || { tasks: [] });
  }
  const opening = (scanBeingOpenedOrNull = { strip: s });
  if (snapOrNull) receiveEveryScanTheOpeningPageCannotFollowYet(snapOrNull);
  try {
    await openScanThenFollowItsQueue(s, snapOrNull, touched, opened);
  } catch (e) {
    reviewOpenedOrNotSay(s, false);
    throw e;
  } finally {
    if (scanBeingOpenedOrNull === opening) {
      scanBeingOpenedOrNull = null;
      SD.letThePageFollowTheRest();
    }
  }
}
const isStreaming = (task) => /^(running|waiting)$/.test(task.state);
let scanBeingOpenedOrNull = null,
  folderOfTheReviewNotOpened = "";
function reviewOpenedOrNotSay(s, isOpened) {
  if (s !== cur) return;
  const folder = scanFolderKnownOf(s);
  if (!isOpened) folderOfTheReviewNotOpened = folder;
  else if (folder === folderOfTheReviewNotOpened) folderOfTheReviewNotOpened = "";
  addButtonShow();
}
function receiveEveryScanTheOpeningPageCannotFollowYet(q) {
  if (!scanBeingOpenedOrNull || !ctl()) return;
  const { strip } = scanBeingOpenedOrNull;
  if (stripWhoseReviewHandlesItsQueue === strip) return;
  for (const x of q.tasks)
    if (x.strip === strip && isStreaming(x))
      SD.receiveBeforeThePageFollows({ strip, name: x.name, id: x.id, boot: q.boot || 0, live: 1,
        keep: x.kind === "preview" });
}
async function openScanThenFollowItsQueue(s, snapOrNull, touched, opened) {
  const ok = await scanOpen(s, !!snapOrNull);
  opened(ok);
  reviewOpenedOrNotSay(s, ok);
  reviewIsOpened(s);
  if (!ok || s !== cur) return;
  const snap = snapOrNull || lastQ;
  holderSay();
  await frameResolutionsRead();
  await ft("focusStripLoad", openScan.focus || "");
  const queuedPreview = snap.tasks.find((x) => x.strip === s && x.kind === "preview");
  const previewNotYetTakenIn = queuedPreview && !openScan.detected;
  if (previewNotYetTakenIn) {
    liveReset();
    await streamStart();
  } else await load();
  if (s !== cur) return;
  stripWhoseReviewHandlesItsQueue = s;
  queueTheScanOpenedWithOrNull = snap;
  await onQueue(staleQ(snap) ? lastQ : snap);
  const { folder } = await libPlace(s);
  if (s !== cur) return;
  addTargetRead(folder);
  if (s === previewWithoutAnAnswer) {
    previewWithoutAnAnswer = "";
    st(SERVER_DID_NOT_ANSWER, 1);
  }
  const mayWaitForAPermissionClick = recoverQueueThenSayOtherFilm(s, touched);
  markRejectionHandledLater(mayWaitForAPermissionClick);
  if (waitForTheTaskList) goOnOnceTheTaskListIsRead(s, touched).catch((e) => st(textForUser(e, SCAN_CHANGE_NOT_KEPT), 1));
}
const recoverQueueThenSayOtherFilm = (s, touched) =>
  recoverQueue(s, touched).then(() => s === cur && s === undecidedForOtherFilm && st(OTHER_FILM_MAY_BE_IN));
function wire() {
  $("live").onpointerdown = (e) => asActor("pointer", () => liveDown(e));
  $("live").onpointermove = liveMove;
  $("live").onpointerup = () => asActor("pointer", liveUp);
  $("live").onpointercancel = () => {
    stripBarRubberBand = null;
    drawMarks();
  };
  const b = $("big");
  b.onpointerdown = onDown;
  b.onpointermove = onMove;
  b.onpointerup = () => asActor("pointer", onUp);
  b.addEventListener("pointermove", (e) => {
    if (drag || !bigView) return;
    const [px, py] = cpos(e),
      at = toStrip({ x: px, y: py, w: 0, h: 0 });
    splitCutPreviewPx = at.x;
    drawMarks();
  });
  b.onpointercancel = () => {
    drag = null;
    drawBig();
  };
  $("name").onchange = () => {
    const isTakenByTheKeyThatLeftIt = actedBy() === "key";
    if (!isTakenByTheKeyThatLeftIt) setName();
  };
  $("fppi").onchange = () => framePpiPick(sel, +$("fppi").value);
  $("ffast").onclick = () => fastestSet(sel, true);
  $("fdmax").onclick = () => fastestSet(sel, false);
  toggleWire($("fdust"), (on) => dustSet(sel, on));
  toggleWire($("fnr"), (on) => nrSet(sel, on));
  $("pfilm").onchange = () => setFilm($("pfilm").value);
  $("ppaper").onchange = () => paperPick($("ppaper").value);
  $("tl").onclick = () => turn(-90);
  $("tr").onclick = () => turn(90);
  $("zm").onclick = toggleZoom;
  $("prev").onclick = () => stepInStripOrder(-1);
  $("next").onclick = () => stepInStripOrder(1);
  $("ok").onclick = () => decide("confirmed");
  $("skip").onclick = () => decide("skipped");
  $("sp").onclick = splitFrame;
  $("mg").onclick = mergeNext;
  $("un").onclick = () => undoEdit(-1);
  $("rd").onclick = () => undoEdit(1);
  $("clr").onclick = clearQ;
  $("kh").onclick = (e) => {
    e.preventDefault();
    keymap();
  };
  $("stop").onclick = async () => {
    if (!task) return;
    qTouch++;
    const stopped = task,
      { id, frames: numbers } = stopped,
      stopping = actionTaken("scan.stop", { task: id, frames: numbers });
    stopped.stopPressed = 1;
    addButtonShow();
    leaveToRetry(numbers, STOPPED);
    if (isScannedInASinglePass(stopped)) stopTheFramesAfter(stopped);
    try {
      const { was } = await api("/api/tasks/" + stopped.id, { method: "DELETE" });
      const hadEndedAlready = was === "dropped";
      if (hadEndedAlready) stopping.notDone();
      else stopping.done();
      st("stopping …");
      if (hadEndedAlready) untilDone(endATaskTheServerHasDropped(stopped), SAVING);
    } catch (e) {
      stopping.notDone({ refused: e.message });
      st(e.message, 1);
    }
  };
  $("againholder").onchange = () => holderPick($("againholder").value);
  $("again").onclick = async () => {
    const s = cur,
      isTooLate = () => startingScan || s !== cur;
    const again = actionTaken("preview.again", { boxes: frameBoxes() });
    if (isTooLate()) {
      again.notDone();
      return;
    }
    isPreviewAgainAsked = true;
    retryButtonsShow();
    try {
      await holderPicksInTurn;
      while (qStale()) await qSync();
      const refused = whyThePreviewIsNotRepeated() || (mayPreviewAgain() ? "" : "the preview stays: a frame was confirmed. Press Add scan");
      if (isTooLate() || refused) {
        again.notDone({ refused: refused || undefined });
        if (!isTooLate()) st(refused, 1);
        return;
      }
      const old = (openScan && openScan.job) || "",
        isOldKept = await isStructural(old);
      if (isTooLate()) {
        again.notDone();
        return;
      }
      await redo(s, "strip");
      if (isTooLate()) {
        again.notDone();
        return;
      }
      jobBeforePreviewAgain = isOldKept ? old : "";
      const boxes = frameBoxes();
      await postPreview(s, openScan.holder.choice);
      await filmShiftForget();
      again.done({ boxes });
      $("pb").style.width = "0";
      liveReset();
      await streamStart();
    } catch (e) {
      const refused = textForUser(e, "the preview could not be started again: try again");
      again.notDone({ refused });
      st(refused, 1);
    } finally {
      isPreviewAgainAsked = false;
      retryButtonsShow();
    }
  };
  $("retryall").onclick = () => scanFramesAgain(queueTable.retry.slice(), "retry");
  addEventListener("keydown", onKey);
  let lastBedSize = "";
  const refit = () => {
    fitWork();
    drawMarks();
    const b = $("bw"),
      phoneBedFollowsItsPrint = !wideView(),
      bedSize = phoneBedFollowsItsPrint ? String(b.clientWidth) : b.clientWidth + "x" + b.clientHeight,
      reviewHidden = !b.clientWidth || (!phoneBedFollowsItsPrint && !b.clientHeight);
    if (reviewHidden || bedSize === lastBedSize) return;
    lastBedSize = bedSize;
    if (sel && !zoomed) redraw();
  };
  addEventListener("resize", refit);
  new ResizeObserver(refit).observe(document.querySelector("header"));
  new ResizeObserver(refit).observe($("bw"));
}
