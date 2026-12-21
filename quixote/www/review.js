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
  const opened = holdWritersFromNowOnUntilTheScanIsRead();
  await closeTheLastScanAfterItsPendingSave();
  await scanFactsWithoutScanRead();
  film = null;
  framesWrittenByTask.clear();
  framesWhoseLastDngFailed.clear();
  frames = [];
  undo = { up: [], re: [] };
  dec = {};
  framePpiOverride = {};
  frameProbeOverride = {};
  frameFastestOverride = {};
  dusts = {};
  nrs = {};
  framesWithDngInLibrary = [];
  sel = 0;
  kk = {};
  turns = {};
  nm = {};
  printEditGenerations = { k: {}, t: {} };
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
  for (const q of writersByWindowTask.values()) wrFail(q, "another scan opened");
  lastWordByFrame.clear();
  writerFinishedByKey.clear();
  if ($("qsw")) $("qsw").textContent = "";
  streamedPreview = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 };
  pickNextSealedFrame = 0;
  scanHasPageJob = 0;
  jobWaitsForPreviewEnd = 0;
  drawMarks();
  $("jobs").innerHTML = "";
  $("fmw").textContent = "";
  edgeMarks.length = 0;
  $("pb").style.width = "0";
  $("again").hidden = true;
  drawBig();
  const touched = qTouch,
    snap = await api("/api/tasks").catch(() => ({ tasks: [] }));
  if (!staleQ(snap)) lastQ = snap;
  if (!ctl()) {
    opened(false);
    return viewer(snap);
  }
  const ok = await scanOpen(s);
  opened(ok);
  if (!ok || s !== cur) return;
  holderSay();
  await frameResolutionsRead();
  await mapBoot().catch((e) => fmSay("focus map: " + textForUser(e, "the scanner's focus settings could not be read")));
  await ft("focusStripLoad", openScan.focus || "");
  if (fm.warn) fmSay(fm.warn);
  const queuedPreview = snap.tasks.find((x) => x.strip === s && x.kind === "preview");
  const previewNotYetTakenIn = queuedPreview && !openScan.detected;
  if (previewNotYetTakenIn) {
    liveReset();
    await streamStart();
  } else await load();
  stripWhoseReviewHandlesItsQueue = s;
  if (s === cur) await onQueue(staleQ(snap) ? lastQ : snap);
  if (s === cur) recoverQueueWithoutWaitingForAPermissionClick(s, touched);
}
async function frameResolutionsRead() {
  longSidePxByPpi = new Map();
  try {
    const ps = [...new Set([...PPI, openScan.ppi].filter((x) => x > 0))];
    for (const r of await ft("resolutions", ps, "", holderOf())) longSidePxByPpi.set(r.ppi, r.px);
  } catch (e) {
    st(textForUser(e, "the frame sizes could not be worked out: reload the page"), 1);
  }
}
function recoverQueueWithoutWaitingForAPermissionClick(s, touched) {
  recoverQueue(s, touched);
}
function wire() {
  $("live").onpointerdown = liveDown;
  $("live").onpointermove = liveMove;
  $("live").onpointerup = liveUp;
  $("live").onpointercancel = () => {
    stripBarRubberBand = null;
    drawMarks();
  };
  const b = $("big");
  b.onpointerdown = onDown;
  b.onpointermove = onMove;
  b.onpointerup = onUp;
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
  $("name").onchange = setName;
  $("fppi").onchange = () => frameSet(sel, +$("fppi").value, probeOf(sel));
  toggleWire($("fprobe"), (on) => frameSet(sel, ppiOf(sel), on ? 1 : 0));
  $("ffast").onclick = () => fastestSet(sel, true);
  $("fdmax").onclick = () => fastestSet(sel, false);
  toggleWire($("fdust"), (on) => dustSet(sel, on));
  toggleWire($("fnr"), (on) => nrSet(sel, on));
  $("pfilm").onchange = () => setFilm("printEmulsion", $("pfilm").value);
  $("ppaper").onchange = () => setFilm("printPaper", $("ppaper").value);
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
  $("tc").onclick = cancelStart;
  $("clr").onclick = clearQ;
  $("kh").onclick = (e) => {
    e.preventDefault();
    keymap();
  };
  $("stop").onclick = async () => {
    qTouch++;
    if (task) task.stopPressed = 1;
    try {
      await api("/api/tasks/" + task.id, { method: "DELETE" });
      cancelStart();
      st("stopping …");
    } catch (e) {
      st(e.message, 1);
    }
  };
  $("again").onclick = async () => {
    try {
      const old = (openScan && openScan.job) || "";
      jobBeforePreviewAgain = (await isStructural(old)) ? old : "";
      await redo(cur, "strip");
      await postPreview(cur, openScan.holder.choice, openScan.ppi);
      $("pb").style.width = "0";
      liveReset();
      await streamStart();
    } catch (e) {
      st(textForUser(e, "the preview could not be started again: try again"), 1);
    }
  };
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
