// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const neverStoppingTheQueue = (say) => (...said) => withoutAnErrorOfItsOwn(() => say(...said));
const scanLogTasks = new Map();
let scanServerBootHeard = null,
  bootWhoseTasksWeFollow = null;
const scansWhosePreviewWePosted = new Set();
function scanLogTaskOf(boot, id) {
  const key = taskKey(boot, id);
  if (!scanLogTasks.has(key))
    scanLogTasks.set(key, { boot, scanId: "", task: null, state: undefined, line: null, runningLine: null, focusChosenLine: null, endOnceNotListed: "", tenthsByStep: new Map() });
  return scanLogTasks.get(key);
}
const taskStateLine = (boot, id) => scanLogTaskOf(boot, id).line;
const taskRunningLine = (boot, id) => scanLogTaskOf(boot, id).runningLine;
const hasNoEndYet = ({ state }) => state !== undefined && !ended(state) && state !== "dropped" && state !== "unknown";
const scanFoldersHeard = new Map(),
  folderByItsName = (scanId) => String(scanId).replace(/(.)\.preview[1-9]\d*$/, "$1");
function scanFolderHeardOf(scanId) {
  if (scanFoldersHeard.has(scanId)) return;
  scanFoldersHeard.set(scanId, folderByItsName(scanId));
  markRejectionHandledLater(libPlace(scanId).then(({ folder }) => scanFoldersHeard.set(scanId, folder)));
}
const scanFolderKnownOf = (scanId) => scanLogPlaces.get(scanId)?.log.folder ?? scanFoldersHeard.get(scanId) ?? folderByItsName(scanId);
function serverBootHeard(boot) {
  const from = scanServerBootHeard;
  if (boot === undefined || boot === from) return;
  scanServerBootHeard = boot;
  if (from === null || !ctl()) return;
  const ofEarlierBoots = [...scanLogTasks.values()].filter((known) => known.boot !== boot);
  for (const known of ofEarlierBoots)
    if (known.endOnceNotListed && known.state === "queued") taskGoneSay(known.boot, known.task, known.endOnceNotListed);
  const open = ofEarlierBoots.filter(hasNoEndYet),
    scanIds = [scanIdOfTheReview(), ...open.map(({ scanId }) => scanId)].filter(Boolean),
    isLogStarted = (scanId) => scanLogPlaces.has(scanId),
    restartedLines = new Map();
  for (const scanId of [...scanIds.filter(isLogStarted), ...scanIds]) {
    const folder = scanFolderKnownOf(scanId);
    if (!restartedLines.has(folder)) restartedLines.set(folder, scanLog(scanId, "server.restarted", { from, to: boot }));
  }
  for (const known of open)
    taskStateSay(known.boot, known.task, "unknown", { cause: restartedLines.get(scanFolderKnownOf(known.scanId)) });
}
const queueHeard = neverStoppingTheQueue(({ boot, tasks }) => {
  serverBootHeard(boot);
  for (const { id, strip } of tasks) {
    scanLogTaskOf(boot, id).scanId = strip;
    scanFolderHeardOf(strip);
  }
});
function taskStateSay(boot, { id, kind, frames = [], reason }, to, { isFound = false, cause = null } = {}) {
  const known = scanLogTaskOf(boot, id),
    from = known.state;
  if (!ctl() || !known.scanId || from === to) return;
  const framesOrNone = frames.length ? frames : undefined,
    fields = { task: id, kind, frames: framesOrNone, from, to, reason: reason || undefined, found: isFound || undefined };
  known.task = { id, kind, frames };
  known.state = to;
  known.line = scanLog(known.scanId, "task.state", fields, [known.line, cause]);
  if (to === "running") known.runningLine = known.line;
}
const taskStatesSay = neverStoppingTheQueue(({ boot, tasks }) => {
  const isFirstLook = bootWhoseTasksWeFollow !== boot,
    isOurPreview = ({ kind, strip }) => kind === "preview" && scansWhosePreviewWePosted.has(strip);
  bootWhoseTasksWeFollow = ctl() ? boot : null;
  if (!ctl()) scansWhosePreviewWePosted.clear();
  for (const task of tasks) taskStateSay(boot, task, task.state, { isFound: isFirstLook && !isOurPreview(task) });
  const listed = new Set(tasks.map(({ id }) => id));
  for (const known of scanLogTasks.values())
    if (known.boot === boot && known.endOnceNotListed && known.task && !listed.has(known.task.id))
      taskGoneSay(boot, known.task, known.endOnceNotListed);
});
const taskGoneSay = neverStoppingTheQueue((boot, task, endIfItWasQueued) => {
  const known = scanLogTaskOf(boot, task.id);
  if (hasNoEndYet(known)) taskStateSay(boot, task, known.state === "queued" ? endIfItWasQueued : "unknown");
});
function taskRemovalAnswered(boot, id, { was, isNotThere }) {
  const known = scanLogTaskOf(boot, id),
    mayBeListed = lastQ.boot !== boot || lastQ.tasks.some((task) => task.id === id);
  if (was === "dropped") known.endOnceNotListed = "dropped";
  else if (isNotThere) known.endOnceNotListed = "unknown";
  if (isNotThere && known.task && !mayBeListed) taskGoneSay(boot, known.task, "unknown");
}
function queuedTasksCleared(boot) {
  for (const known of scanLogTasks.values())
    if (known.boot === boot && known.state === "queued") known.endOnceNotListed ||= "dropped";
}

const scanNotStartedLastWhy = new Map();
function scanNotStartedSay(scanId, why, { isRepeatSaid = false } = {}) {
  if (!ctl() || !scanId || (!isRepeatSaid && scanNotStartedLastWhy.get(scanId) === why)) return;
  scanNotStartedLastWhy.set(scanId, why);
  scanLog(scanId, "scan.not_started", { why });
}
function scanNotStartedShown(scanId, why, errorOrUndefined) {
  if (!ctl() || !scanId) return;
  scanNotStartedLastWhy.set(scanId, why);
  scanLogOnceASecond(scanId, "scan.not_started", why, { why, error: errorOrUndefined && errorNotIn(why, errorOrUndefined) });
}

const lineSurelyChangedSomething = (entry) =>
  !!entry && !!entry.fields && !("refused" in entry.fields) && entry.fields.changed !== false;
const linesOfTheDecisionsInUse = neverStoppingTheQueue((scanId, numbers) => {
  const matched = scanLogLatest(scanId, "frames.matched");
  return numbers.map((n) => [n, scanLogLatest(scanId, "frame.decided", n)])
    .filter(([n, entry]) => lineSurelyChangedSomething(entry) && entry.fields.to === dec[n] &&
      !(matched && scanLogIsMadeAfter(matched, entry)))
    .map(([, entry]) => entry);
});
const focusLinesTheTaskStartsFrom = neverStoppingTheQueue((scanId, { offset_from: offsetFrom, lean_from: leanFrom }) =>
  [offsetFrom, leanFrom].filter(Boolean).map(({ frame, offset }) => {
    const entry = scanLogLatest(scanId, "focus.chosen", frame),
      { frame: chosenFor, peak } = (entry && entry.fields) || {};
    return chosenFor === frame && Number.isFinite(peak) && Math.abs(peak - offset) < 1 ? entry : null;
  }));
async function scanPlannedEstimatesAdded(scanId, line, fields, plannedJobText) {
  const estimate_s = {};
  for (const n of fields.frames) {
    const isPlanOver = !!pvOpen() || scanLogLatest(scanId, "scan.planned", n) !== line;
    if (isPlanOver) return;
    const estimate = await ft("frameEstimate", plannedJobText, n, singlePassIsOn(), scanId).catch(() => null);
    estimate_s[n] = estimate ? estimate.seconds : null;
  }
  const isWrittenAlready = !!line.id;
  if (isWrittenAlready) scanLog(scanId, "scan.planned", { ...fields, estimate_s }, [line]);
  else line.fields = scanLogFieldsCopied({ ...fields, estimate_s });
}
const scanPlannedSay = neverStoppingTheQueue((scanId, planned, decisionLines, { windows, text }) => {
  const fields = { frames: planned, windows },
    line = scanLog(scanId, "scan.planned", fields, decisionLines);
  markRejectionHandledLater(scanPlannedEstimatesAdded(scanId, line, fields, text));
  return line;
});
const scanQueuedSay = neverStoppingTheQueue((scanId, task, { plannedLine, decisionLines, focusLines }) => {
  const { id, name, frames, body, rescan: isRescan, offset_from: offsetFrom, lean_from: leanFrom } = task,
    known = scanLogTaskOf(lastQ.boot, id),
    line = scanLog(scanId, "scan.queued", {
      task: id, name, frames, rescan: !!isRescan, body,
      offset_from_frame: offsetFrom?.frame, lean_from_frame: leanFrom?.frame,
    }, [plannedLine, ...decisionLines.filter(({ fields }) => frames.includes(fields.frame)), ...focusLines]);
  known.scanId = scanId;
  if (!known.line) Object.assign(known, { task: { id, kind: "scan", frames }, state: "queued", line });
  return line;
});

const PROGRESS_OF_A_STEP = /^progress (\w+) (\d+)\/(\d+)$/;
const tenthsOfTheStreamByTask = new Map();
function isTenthReachedFirst(tenthsByStep, { step, tenth }) {
  if (tenth <= (tenthsByStep.get(step) ?? -1)) return false;
  tenthsByStep.set(step, tenth);
  return true;
}
function scannerLineMeaning(text, id) {
  const task = id || undefined,
    [isProgress, step, done, all] = PROGRESS_OF_A_STEP.exec(text) || [];
  if (!isProgress) return { topic: "scanner.line", fields: { task, text, from: "scan server" } };
  const fields = { task, step, tenth: Math.floor((10 * done) / all) };
  if (!tenthsOfTheStreamByTask.has(id)) tenthsOfTheStreamByTask.set(id, new Map());
  return isTenthReachedFirst(tenthsOfTheStreamByTask.get(id), fields) ? { topic: "task.progress", fields } : null;
}

const framesUndecided = (before, after) =>
  after.filter((f, i) => f.decision !== before[i].decision).map((f) => f.n);
function framesUndecidedSay(scanId, scan, numbers, rule, dir = lib.dir) {
  if (!numbers.length) return;
  scanLogBehindItsStart({ scanId, scanOrNull: scan, dir }, "frames.undecided", { frames: numbers, from: "confirmed", to: "pending", rule });
}
