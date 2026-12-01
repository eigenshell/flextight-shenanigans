// SPDX-License-Identifier: GPL-2.0-or-later
// Confirmed frames sent to the queue: the countdown, one task a window.
// A part of the review screen: review.js lists the parts.
"use strict";

// the countdown before confirmed frames go to the queue (startT: its
// cancel, clock.js's, null when none; startMs: its length); full: a POST got 507 (the
// frames wait for a task to end); wins: the windows scanned whole (a
// window sent again is a rescan, _g<k>)
let startT = null,
  startMs = 3000,
  full = 0;
const wins = new Set();
// the confirmed frames in no task, not to retry, not written (or set for
// a rescan): the engine's (qx_queue.c "table"; read it fresh)
const todoFrames = () => qt.todo.slice();
// each decision starts the countdown again; at its end the confirmed
// frames not in a task go to the queue. Not while this strip's preview is
// open (its frames still coming): its end starts the countdown
async function maybeStart() {
  try {
    while (qStale()) await qSync();
  } catch (e) {
    return st(e.message, 1);
  }
  if (!frames.length || !ctl()) return;
  if (pvOpen()) return;
  const todo = todoFrames();
  if (!todo.length) return;
  const nopx = todo.find((n) => !pxOf(n));
  if (nopx) return st("no resolution for frame " + nopx, 1);
  if (startT) startT();
  $("tt").textContent =
    ([...tk.values()].some((j) => !j.closed && j.kind !== "preview")
      ? "adding "
      : "starting the scan of ") +
    todo.length +
    " frame" +
    (todo.length > 1 ? "s" : "") +
    " …";
  $("toast").hidden = false;
  // (still counting while qt is made fresh: a cancel or a new countdown
  // meanwhile wins)
  const t = clockAfter(startMs, async () => {
    try {
      while (qStale()) await qSync();
    } catch (e) {
      return st(e.message, 1);
    }
    if (startT !== t) return;
    startT = null;
    $("toast").hidden = true;
    enqueue(todoFrames());
  });
  startT = t;
}
function cancelStart() {
  if (!startT) return;
  startT();
  startT = null;
  $("toast").hidden = true;
  st("scan not started: confirm or skip a frame to start it");
}
// frames -> the queue: one task per window of their plan not yet queued
// or landed (by name); a rescan is planned apart (its own window). Each
// window's focus planned by the engine (ft("tasks"), spec 2026-11-25):
// the prior, and a search from it where the frames peek. While a
// window's search runs, the windows after it wait: their prior takes
// its result (the strip's deviation). One change to the queue at a time (bq); a frame
// no longer confirmed when its turn comes stays out
const enqueue = (todo) =>
  (bq = bq
    .then(async () => {
      todo = todo.filter((n) => !jobOf(n) && dec[n] === "confirmed");
      if (!todo.length) return;
      const re = todo.filter((n) => rescan.has(n)),
        add = todo.filter((n) => !rescan.has(n));
      if (re.length) await postPlan(re, 1);
      if (add.length) await postPlan(add, 0);
      jobs();
      drawMarks();
    })
    .catch((e) => st(e.message, 1)));
// the windows of frames ns as tasks at the queue's tail; a full queue
// (507) keeps the frames back until a task ends
async function postPlan(ns, re) {
  if (!fmHolder)
    return st(
      "pick the holder: " +
        ((scan && scan.holder.note) || "the barcode named none") +
        " (cannot plan)",
      1,
    );
  await ft("focusmapUse", fmHolder);
  const ds = await planFor(ns),
    ts = await ft("tasks", cur);
  for (const t of ts) {
    if (sweeping()) return;
    // the engine's record (qx_plan_task): none for a task open already,
    // or a window done unless rescanned (then named <name>_g<k>)
    const p = await ft("planTask", {
      task: t,
      open: [...tk.values()].filter((j) => !j.closed).map((j) => j.name),
      wins: [...wins],
      rescan: re,
      dofs: ds,
      asked: ns,
    });
    if (!p) continue;
    let o;
    try {
      // a retry of a window whose task ended: that task dropped first
      await redo(cur, p.record.name);
      o = await post("/api/tasks", p.record.body);
    } catch (e) {
      if (!/queue full|too many strips/.test(e.message)) throw e;
      full = 1;
      return st(p.full, 1);
    }
    const j = Object.assign({ id: o.id }, p.record);
    own(j);
    // rule 9: a focus from history said; the scan records what its
    // frames used (spec 9)
    if (p.say) st(p.say);
    if (p.focus) focusPut(j, p.focus);
  }
}
// a task this page sent: the event stream may have brought it first
// (without what the page sent): merged there; a sweep already waiting is
// answered now
function own(j) {
  const x = tk.get(j.id);
  if (x) {
    for (const k of ["body", "keys", "dof", "rescan", ...FMK]) x[k] = j[k];
    j = x;
  } else tk.set(j.id, j);
  keep(j);
  if (j.srv === "waiting") answer(j);
  return j;
}
// the focus map's facts of a task the page planned (its answer needs
// them after a reload too)
const FMK = ["src", "bucket", "scan", "step", "width", "reference",
  "typical", "lean", "frame", "band", "found"];
// what the page sent for a task, kept per tab (a reload answers its
// sweep and cuts its window with them): body, share keys, scores so far,
// when it began to wait, the focus map's facts
const keep = (j) =>
  ss(
    "t:" + cur + ":" + j.name,
    JSON.stringify({
      body: j.body,
      keys: j.keys,
      sharp: j.sharp,
      more: j.more,
      wait: j.wait,
      fm: Object.fromEntries(FMK.map((k) => [k, j[k]])),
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
  const j = [...tk.values()].find((x) => x.name === name);
  return (j && j.keys) || (kept(name) || {}).keys || null;
};
