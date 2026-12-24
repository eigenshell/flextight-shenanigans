// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let cancelCountdown = null,
  countdownMs = 3000,
  queueFull = 0;
const windowsScannedWhole = new Set();
const todoFrames = () => queueTable.todo.filter(fitsTheFolder);
async function maybeStart() {
  try {
    while (qStale()) await qSync();
  } catch (e) {
    return st(textForUser(e, QUEUE_NOT_READ), 1);
  }
  if (!frames.length || !ctl() || !mayQueueFrames()) return;
  if (pvOpen()) return;
  const todo = todoFrames();
  if (!todo.length) return;
  const nopx = todo.find((n) => !pxOf(n));
  if (nopx)
    return st(
      longSidePxByPpi.size
        ? "frame " + nopx + ": this holder does not scan " + ppiOf(nopx) + " ppi: pick another resolution, then Confirm"
        : "no resolution for frame " + nopx,
      1,
    );
  if (waitForTheTaskList) return st(TASK_LIST_NOT_READ, 1);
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
      if (cancelCountdown === thisCountdown) endCountdown();
      return st(textForUser(e, QUEUE_NOT_READ), 1);
    }
    if (cancelCountdown !== thisCountdown) return;
    cancelCountdown = null;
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
function cancelStart() {
  if (!cancelCountdown) return;
  endCountdown();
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
  await ft("focusmapUse", focusMapHolderType);
  estRedo();
  const ds = await planFor(frameNumbers),
    ts = await ft("tasks", cur);
  for (const t of ts) {
    if (probing()) return;
    const p = await ft("planTask", {
      task: t,
      open: [...stripTasksById.values()].filter((j) => !j.closed).map((j) => j.name),
      wins: [...windowsScannedWhole],
      rescan: isRescan,
      dofs: ds,
      asked: frameNumbers,
    });
    if (!p) continue;
    for (const cut of t.cut || []) logSay("engine", cut);
    let o;
    try {
      await redo(cur, p.record.name);
      o = await post("/api/tasks", p.record.body);
    } catch (e) {
      if (!/queue full|too many strips/.test(e.message)) throw e;
      queueFull = 1;
      return st(p.full, 1);
    }
    const j = Object.assign({ id: o.id }, p.record);
    ownSentTaskMergedIntoTheEventThatCameFirst(j);
    if (p.say) st(p.say);
    if (p.focus) focusPut(j, p.focus);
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
const keysOf = (name) => {
  const j = [...stripTasksById.values()].find((x) => x.name === name);
  return (j && j.keys) || (kept(name) || {}).keys || null;
};
