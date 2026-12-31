// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let decisionQueue = Promise.resolve();
function decide(d) {
  if (!ctl()) return d === "confirmed" && openTheScanAgainInControl();
  const decision = actionTaken("frame.decided", { ...decisionNow(sel), to: d });
  return (decisionQueue = decisionQueue
    .then(async () => {
      while (qStale()) await qSync();
      decideNow(d, decision);
    })
    .catch((e) => {
      const refused = textForUser(e, "the frame could not be marked: try again");
      decision.notDone({ refused });
      st(refused, 1);
    }));
}
const decisionNow = (n) => ({ frame: n, from: dec[n] || "pending", box: frame(n) && frameBox(frame(n)) });
function decideNow(d, decision) {
  const f = frame(sel);
  if (!decision.isOfTheOpenScan()) return decision.notDone();
  const fields = decisionNow(sel),
    causes = [latestBoxLine(sel)];
  if (!f || !mayQueueFrames()) {
    decision.notDone(fields, causes);
    return;
  }
  if (d === "confirmed" && !sayUnlessItFitsTheFolder(f.n)) {
    decision.notDone({ ...fields, refused: whyItDoesNotFitTheFolder(f.n) }, causes);
    return;
  }
  qTouch++;
  const j = jobOf(f.n),
    o = queueTable.decide[f.n];
  lastDecisionAsked[f.n] = d;
  if (o[d] === "unconfirm") return unconfirm(f, j, d, decision);
  if (o[d] !== "set") {
    decision.notDone({ ...fields, refused: o[d] }, causes);
    return st(o[d], 1);
  }
  decision.done({ ...fields, changed: framesToRetry.has(f.n) || undefined }, causes);
  if (d === "confirmed") {
    framesToRetry.delete(f.n);
    framesWhoseLastDngFailed.delete(f.n);
  }
  scanAgainPressIsDecidedOver(f.n, d);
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
  maybeStart({ isAfterConfirm: d === "confirmed" });
}
function showTheEnginesAfterStateUntilTheNextTable(n, after) {
  if (after !== queueTable.state[n]) queueTable.button[n] = "";
  queueTable.state[n] = after;
}
const lastDecisionAsked = {};
const unconfirm = (f, j, d, decision) => {
  const outcome = (fields) => [{ ...(decision.isOfTheOpenScan() && decisionNow(f.n)), ...fields }, [latestBoxLine(f.n, decision.scanId)]];
  return (queueChangesInTurn = queueChangesInTurn
    .then(async () => {
      if (lastDecisionAsked[f.n] !== d) {
        decision.notDone(...outcome());
        return maybeStart();
      }
      let rest = [],
        dropped;
      if (!j.closed && j.frames.includes(f.n)) {
        const { boot } = lastQ,
          path = "/api/tasks/" + j.id,
          r = await fetchSayingWhyNot(path, {
            method: "DELETE",
            headers: H(),
          }),
          o = await r.json().catch(() => ({}));
        if (!r.ok && r.status !== 404) {
          const why = o.error || r.status + " " + r.statusText;
          scanLogRequestFailed("DELETE", path, r.status, why);
          throw new Error(why);
        }
        taskRemovalAnswered(boot, j.id, { was: o.was, isNotThere: r.status === 404 });
        if (o.was === "dropped") dropped = j.id;
        if (o.was === "stopping") j.stopping = 1;
        else {
          stripTasksById.delete(j.id);
          rest = j.frames.filter((n) => n !== f.n);
        }
      }
      if (decision.isOfTheOpenScan()) decision.done(...outcome());
      else decision.notDone(...outcome({ dropped }));
      dec[f.n] = d;
      scanSave();
      jobs();
      drawStrip();
      if (rest.length) enqueue(rest);
    })
    .catch((e) => {
      const refused = textForUser(e, "the frame could not be taken back: try again");
      decision.notDone(...outcome({ refused }));
      st(refused, 1);
    }));
};
const inRun = (f) => {
    const j = jobOf(f.n);
    return !!j && j.state !== "queued" && stateOf(f) !== "done";
  },
  inRunSaid = (f) =>
    "frame " +
    f.n +
    " is in the job scanning now: Stop ends that job (its frames to retry)";
