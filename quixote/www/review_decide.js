// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let decisionQueue = Promise.resolve();
const decide = (d) =>
  (decisionQueue = decisionQueue
    .then(async () => {
      while (qStale()) await qSync();
      decideNow(d);
    })
    .catch((e) => st(textForUser(e, "the frame could not be marked: try again"), 1)));
function decideNow(d) {
  const f = frame(sel);
  if (!f || !mayQueueFrames()) return;
  if (d === "confirmed" && !sayUnlessItFitsTheFolder(f.n)) return;
  qTouch++;
  const j = jobOf(f.n),
    o = queueTable.decide[f.n];
  lastDecisionAsked[f.n] = d;
  if (o[d] === "unconfirm") return unconfirm(f, j, d);
  if (o[d] !== "set") return st(o[d], 1);
  if (d === "confirmed") {
    framesToRetry.delete(f.n);
    framesWhoseLastDngFailed.delete(f.n);
  }
  dec[f.n] = d;
  showTheEnginesAfterStateUntilTheNextTable(f.n, o.after[d]);
  scanSave();
  jobs();
  drawStrip();
  if (d !== "pending") {
    if (o.next !== null) pick(o.next);
    else {
      pick(f.n);
      pickNextSealedFrame = 1;
    }
  }
  maybeStart();
}
const showTheEnginesAfterStateUntilTheNextTable = (n, after) => (queueTable.state[n] = after);
const lastDecisionAsked = {};
const unconfirm = (f, j, d) =>
  (queueChangesInTurn = queueChangesInTurn
    .then(async () => {
      if (lastDecisionAsked[f.n] !== d) return maybeStart();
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
          stripTasksById.delete(j.id);
          rest = j.frames.filter((n) => n !== f.n);
        }
      }
      dec[f.n] = d;
      scanSave();
      jobs();
      drawStrip();
      if (rest.length) enqueue(rest);
    })
    .catch((e) => st(textForUser(e, "the frame could not be taken back: try again"), 1)));
const inRun = (f) => {
    const j = jobOf(f.n);
    return !!j && j.state !== "queued" && stateOf(f) !== "done";
  },
  inRunSaid = (f) =>
    "frame " +
    f.n +
    " is in the job scanning now: Stop ends that job (its frames to retry)";
