// SPDX-License-Identifier: GPL-2.0-or-later
// A frame confirmed, skipped or set back to pending.
// A part of the review screen: review.js lists the parts.
"use strict";

// decisions one at a time, in the order asked, each on a fresh qt (its
// outcome per frame: the engine's qx_queue.c "table")
let dq = Promise.resolve();
const decide = (d) =>
  (dq = dq
    .then(async () => {
      while (qStale()) await qSync();
      decideNow(d);
    })
    .catch((e) => st(e.message, 1)));
function decideNow(d) {
  const f = frame(sel);
  if (!f) return;
  qTouch++;
  const j = jobOf(f.n),
    o = qt.decide[f.n];
  want[f.n] = d;
  if (o[d] === "unconfirm") return unconfirm(f, j, d);
  if (o[d] !== "set") return st(o[d], 1);
  // a retry: sent again
  if (d === "confirmed") {
    failed.delete(f.n);
    ledFailed.delete(f.n);
  }
  dec[f.n] = d;
  // its new state shown at once, as before the table (the engine's
  // "after"; the rest of qt is made fresh by the draws below)
  qt.state[f.n] = o.after[d];
  scanSave();
  jobs();
  drawStrip();
  if (d !== "pending") {
    if (o.next !== null) pick(o.next);
    else {
      pick(f.n);
      waiting = 1;
    }
  }
  maybeStart();
}
// a frame out of its queued window task: the task dropped (DELETE; one
// that started meanwhile is stopped: its other frames to retry) and its
// other frames, still confirmed, sent again at once as their own window
// (re-planned). A decision made after it (want: the last one per frame)
// wins: then nothing changes here
const want = {};
const unconfirm = (f, j, d) =>
  (bq = bq
    .then(async () => {
      if (want[f.n] !== d) return maybeStart();
      let rest = [];
      if (!j.closed && j.frames.includes(f.n)) {
        const r = await fetch("/api/tasks/" + j.id, {
            method: "DELETE",
            headers: H(),
          }),
          o = await r.json().catch(() => ({}));
        if (!r.ok && r.status !== 404)
          throw new Error(o.error || r.status + " " + r.statusText);
        if (o.was === "stopping") j.stopping = 1;
        else {
          tk.delete(j.id);
          rest = j.frames.filter((n) => n !== f.n);
        }
      }
      dec[f.n] = d;
      scanSave();
      jobs();
      drawStrip();
      if (rest.length) enqueue(rest);
    })
    .catch((e) => st(e.message, 1)));
// a frame of the job that runs (not yet landed): no decision change, its
// job's Stop instead
const inRun = (f) => {
    const j = jobOf(f.n);
    return !!j && j.state !== "queued" && stateOf(f) !== "done";
  },
  RUN = (f) =>
    "frame " +
    f.n +
    " is in the job scanning now: Stop ends that job (its frames to retry)";
