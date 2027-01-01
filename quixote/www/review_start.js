// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let cancelCountdown = null,
  countdownMs = 3000,
  queueFull = 0;
const windowsScannedWhole = new Set();
const todoFrames = () => queueTable.todo.filter(fitsTheFolder);
function scanNotStartedAndWhy(scanId, why, errorOrUndefined) {
  scanNotStartedShown(scanId, why, errorOrUndefined);
  st(why, 1, NO_SCAN_LOG);
}
async function maybeStart({ isAfterConfirm = false } = {}) {
  const asked = cur,
    notStarted = (why) => scanNotStartedSay(cur, why, { isRepeatSaid: isAfterConfirm });
  try {
    while (qStale()) await qSync();
  } catch (e) {
    return scanNotStartedAndWhy(asked, textForUser(e, QUEUE_NOT_READ), e);
  }
  if (!ctl()) return;
  if (pvOpen()) return notStarted("the preview is running");
  if (!frames.length) return notStarted("the preview has no frames");
  if (!mayQueueFrames()) return notStarted(startingScan ? "another preview is being started" : "the scan is not open");
  const todo = todoFrames();
  if (!todo.length) return notStarted("no confirmed frame waits to be scanned");
  const nopx = todo.find((n) => !pxOf(n));
  if (nopx)
    return scanNotStartedAndWhy(
      cur,
      longSidePxByPpi.size
        ? "frame " + nopx + ": this holder does not scan " + ppiOf(nopx) + " ppi: pick another resolution, then Confirm"
        : "no resolution for frame " + nopx,
    );
  if (waitForTheTaskList) return scanNotStartedAndWhy(cur, TASK_LIST_NOT_READ);
  if (cancelCountdown) cancelCountdown();
  $("tt").textContent =
    ([...stripTasksById.values()].some((j) => !j.closed && j.kind !== "preview")
      ? "adding "
      : "starting the scan of ") +
    todo.length +
    " frame" +
    (todo.length > 1 ? "s" : "") +
    " …";
  $("toast").hidden = false;
  const thisCountdown = clockAfter(countdownMs, async () => {
    try {
      while (qStale()) await qSync();
    } catch (e) {
      const why = textForUser(e, QUEUE_NOT_READ);
      if (cancelCountdown !== thisCountdown) return st(why, e, ctl() ? asked : NO_SCAN_LOG);
      endCountdown();
      return scanNotStartedAndWhy(asked, why, e);
    }
    if (cancelCountdown !== thisCountdown) return;
    cancelCountdown = null;
    pressesToTakeBack.clear();
    $("toast").hidden = true;
    untilDone(enqueue(todoFrames()), "frames are being queued");
  });
  cancelCountdown = thisCountdown;
  addButtonShow();
}
function endCountdown() {
  if (!cancelCountdown) return;
  cancelCountdown();
  cancelCountdown = null;
  addButtonShow();
  $("toast").hidden = true;
}
function cancelStart(by = actedBy(), causes = []) {
  const isCounting = !!cancelCountdown;
  const cancelling = actionTaken("scan.start_cancelled", { frames: isCounting ? todoFrames() : undefined }, by);
  if (!isCounting) {
    cancelling.notDone({}, causes);
    return;
  }
  endCountdown();
  cancelling.done({}, causes);
  takeBackTheScanAgainPresses();
  if (isASinglePassOpen()) {
    leaveTheFramesNotQueuedToRetry();
    return st("scan not started: its frames to retry (Confirm)");
  }
  st("scan not started: confirm or skip a frame to start it");
}
const enqueue = (todo) =>
  (queueChangesInTurn = queueChangesInTurn
    .then(async () => {
      if (!mayQueueFrames() || waitForTheTaskList) return;
      const groups = await queueCallUntilInputHolds(
        "post",
        () => JSON.stringify(Object.assign(qPage(), { todo: todo.filter(fitsTheFolder) })),
        (r) => r,
      );
      if (!groups.length) return;
      for (const g of groups) await postPlan(g.frames, g.rescan);
      jobs();
      drawMarks();
    })
    .catch((e) => st(textForUser(e, "the frames could not be queued for scanning: try again"), 1)));
async function postPlan(frameNumbers, isRescan) {
  if (!focusMapHolderType)
    return st(
      "pick the holder: " +
        ((openScan && openScan.holder.note) || "the barcode named none") +
        " (cannot plan)",
      1,
    );
  await scannerSettingsReadAgainForNewSettings().catch((e) => logSay("focus.txt", e.message));
  await ft("focusmapUse", focusMapHolderType);
  estRedo();
  const s = cur,
    { dofs, plannedLine, decisionLines } = await planFor(frameNumbers),
    ts = await ft("tasks", s, singlePassIsOn());
  for (const t of ts) {
    if (probing() || awaitsTheFilmShift()) return;
    const p = await ft("planTask", {
      task: t,
      open: [...stripTasksById.values()].filter((j) => !j.closed).map((j) => j.name),
      wins: [...windowsScannedWhole],
      rescan: isRescan,
      dofs,
      asked: frameNumbers,
    });
    if (!p) continue;
    const focusLines = focusLinesTheTaskStartsFrom(s, p.record);
    for (const cut of t.cut || []) logSay("engine", cut, s);
    let o;
    try {
      await redo(cur, p.record.name);
      singlePassNamesTheCalibrationsKept(p.record.body);
      o = await post("/api/tasks", p.record.body);
      singlePassTaskSent(o.id, p.record.body);
    } catch (e) {
      if (!/queue full|too many strips/.test(e.message)) throw e;
      queueFull = 1;
      return st(p.full, 1);
    }
    const j = Object.assign({ id: o.id }, p.record);
    noteWhatTheTaskScans(s, j);
    focusStartSay(s, j, scanQueuedSay(s, j, { plannedLine, decisionLines, focusLines }));
    ownSentTaskMergedIntoTheEventThatCameFirst(j);
    if (p.say) st(p.say);
    if (!p.focus) continue;
    scanLog(s, "focus.not_probed", { frames: j.frames, source: p.focus.source, offset: p.focus.offset });
    focusPut(j, p.focus);
  }
}
function ownSentTaskMergedIntoTheEventThatCameFirst(j) {
  const taskTheEventStreamBroughtFirst = stripTasksById.get(j.id);
  if (taskTheEventStreamBroughtFirst) {
    for (const k of TASK_KEYS_ONLY_THE_SENDING_PAGE_KNOWS) taskTheEventStreamBroughtFirst[k] = j[k];
    j = taskTheEventStreamBroughtFirst;
  } else stripTasksById.set(j.id, j);
  keep(j);
  if (j.srv === "waiting") answer(j);
  return j;
}
const FOCUS_MAP_TASK_KEYS = ["src", "bucket", "scan", "step", "width", "reference",
  "lean", "frame", "band", "found"];
const TASK_KEYS_ONLY_THE_SENDING_PAGE_KNOWS = ["body", "keys", "dof", "rescan", ...FOCUS_MAP_TASK_KEYS];
const keep = (j) =>
  ss(
    "t:" + cur + ":" + j.name,
    JSON.stringify({
      body: j.body,
      keys: j.keys,
      sharp: j.sharp,
      more: j.more,
      wait: j.wait,
      fm: Object.fromEntries(FOCUS_MAP_TASK_KEYS.map((k) => [k, j[k]])),
    }),
  );
const kept = (name) => {
  try {
    return JSON.parse(ss("t:" + cur + ":" + name) || "null");
  } catch (e) {
    return null;
  }
};
const keysOf = (name, id) => {
  const named = [...stripTasksById.values()].filter((x) => x.name === name),
    j = named.find((x) => x.id === id) || named[0];
  return (j && j.keys) || (kept(name) || {}).keys || null;
};
