// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let queueFull = 0;
const windowsScannedWhole = new Set();
const SCAN_IS_ABOUT_TO_START = "a scan is about to start";
const aboutToStartUntil = (queued, scanId) => untilDone(queued, SCAN_IS_ABOUT_TO_START, scanId);
const isScanAboutToStart = () => [...workUnderWay.values()].some(({ said }) => said === SCAN_IS_ABOUT_TO_START);
function scanNotStartedAndWhy(scanId, why, errorOrUndefined) {
  scanNotStartedShown(scanId, why, errorOrUndefined);
  st(why, 1, NO_SCAN_LOG);
}
const THE_SCAN_WAS_LEFT = "another scan was opened first";
const isLeft = ({ scanId, scan }) => cur !== scanId || openScan !== scan;
function throwIfLeft(review) {
  if (isLeft(review)) throw new Error(THE_SCAN_WAS_LEFT);
}
function maybeStart({ isAfterConfirm = false } = {}) {
  const review = { scanId: cur, scan: openScan },
    notStarted = (why) => scanNotStartedSay(review.scanId, why, { isRepeatSaid: isAfterConfirm });
  return (queueChangesInTurn = queueChangesInTurn
    .then(() => startTheConfirmedFrames(review, notStarted))
    .catch((e) => {
      if (isLeft(review)) return notStarted(THE_SCAN_WAS_LEFT);
      st(textForUser(e, "the frames could not be queued for scanning: try again"), 1);
    }));
}
async function startTheConfirmedFrames(review, notStarted) {
  const { scanId } = review;
  try {
    while (qStale()) await qSync();
  } catch (e) {
    throwIfLeft(review);
    return scanNotStartedAndWhy(scanId, textForUser(e, QUEUE_NOT_READ), e);
  }
  throwIfLeft(review);
  if (!ctl()) return;
  if (pvOpen()) return notStarted("the preview is running");
  if (!frames.length) return notStarted("the preview has no frames");
  if (!mayQueueFrames()) return notStarted(startingScan ? "another preview is being started" : "the scan is not open");
  const todo = queueTable.todo.filter(fitsTheFolder);
  if (!todo.length) return notStarted("no confirmed frame waits to be scanned");
  const nopx = todo.find((n) => !pxOf(n));
  if (nopx)
    return scanNotStartedAndWhy(
      scanId,
      longSidePxByPpi.size
        ? frameSaid(nopx) + ": this holder does not scan " + ppiOf(nopx) + " ppi: pick another resolution, then Confirm"
        : "no resolution for " + frameSaid(nopx),
    );
  if (waitForTheTaskList) return scanNotStartedAndWhy(scanId, TASK_LIST_NOT_READ);
  await aboutToStartUntil(queueTheFrames(review, todo), scanId);
}
async function queueTheFrames(review, todo) {
  const groups = await queueCallUntilInputHolds(
    "post",
    () => JSON.stringify(Object.assign(qPage(), { todo })),
    (r) => r,
  );
  for (const g of groups) {
    throwIfLeft(review);
    await postPlan(review, g.frames, g.rescan);
  }
  jobs();
  drawMarks();
}
async function postPlan(review, frameNumbers, isRescan) {
  const { scanId } = review;
  if (!holderOf())
    return st(
      "pick the holder: " +
        ((openScan && openScan.holder.note) || "the barcode named none") +
        " (cannot plan)",
      1,
    );
  await scannerSettingsReadAgainForNewSettings().catch((e) => logSay("focus.txt", e.message));
  throwIfLeft(review);
  const { dofs, tasks, plannedLine, decisionLines } = await planFor(frameNumbers);
  for (const t of tasks) {
    throwIfLeft(review);
    const notAsked = t.task.frames.filter((n) => !frameNumbers.includes(n));
    if (notAsked.length)
      return scanNotStartedAndWhy(scanId, "the scan was not started: it held frames not asked for: " + notAsked.map(frameLabel).join(", "));
    if (probing() || awaitsTheFilmShift()) return;
    const p = await ft("planTask", {
      task: t,
      open: [...stripTasksById.values()].filter((j) => !j.closed).map((j) => j.name),
      wins: [...windowsScannedWhole],
      rescan: isRescan,
      dofs,
      asked: frameNumbers,
      labels: frameLabels(),
    });
    if (!p) continue;
    const focusLines = focusLinesTheTaskStartsFrom(scanId, p.record);
    for (const cut of t.cut || []) logSay("engine", cut, scanId);
    let o;
    try {
      await redo(scanId, p.record.name);
      throwIfLeft(review);
      singlePassNamesTheCalibrationsKept(p.record.body);
      o = await post("/api/tasks", p.record.body);
      singlePassTaskSent(o.id, p.record.body);
    } catch (e) {
      if (!/queue full|too many strips/.test(e.message)) throw e;
      queueFull = 1;
      return st(p.full, 1);
    }
    const j = Object.assign({ id: o.id }, p.record);
    noteWhatTheTaskScans(scanId, j);
    focusStartSay(scanId, j, scanQueuedSay(scanId, j, { plannedLine, decisionLines, focusLines }));
    if (isLeft(review)) {
      keep(j, scanId);
      continue;
    }
    ownSentTaskMergedIntoTheEventThatCameFirst(j);
    if (!p.focus) continue;
    scanLog(scanId, "focus.not_probed", { frames: j.frames, source: p.focus.source, offset: p.focus.offset });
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
const FOCUS_TASK_KEYS = ["src", "bucket", "scan", "step", "reference",
  "lean", "frame", "band", "found"];
const TASK_KEYS_ONLY_THE_SENDING_PAGE_KNOWS = ["body", "keys", "dof", "rescan", ...FOCUS_TASK_KEYS];
const keep = (j, scanId = cur) =>
  ss(
    "t:" + scanId + ":" + j.name,
    JSON.stringify({
      body: j.body,
      keys: j.keys,
      sharp: j.sharp,
      more: j.more,
      wait: j.wait,
      fm: Object.fromEntries(FOCUS_TASK_KEYS.map((k) => [k, j[k]])),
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
