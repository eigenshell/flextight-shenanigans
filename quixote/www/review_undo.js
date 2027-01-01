// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let undo = { up: [], re: [] };
async function undoSnap(op, nums) {
  if (!ctl() || !openScan) return null;
  const text = openScan.job;
  if (!text) return null;
  return {
    text,
    op,
    nums: (nums || []).slice(),
    when: new Date().toISOString().slice(0, 19) + "Z",
  };
}
const undoTrim = (u = undo) =>
  queueCallUntilInputHolds(
    "undoTrim",
    () => JSON.stringify({ up: u.up.map((e) => e.text.length), re: u.re.map((e) => e.text.length) }),
    (r) => {
      u.up.splice(0, r.up);
      u.re.splice(0, r.re);
    },
  );
async function undoPush(e) {
  if (!e) return;
  const steps = undo;
  while (qStale()) await qSync();
  steps.re = [];
  e.started = startedNow();
  steps.up.push(e);
  await undoTrim(steps);
  editButtons();
}
function undoClear() {
  undo = { up: [], re: [] };
  editButtons();
}
const startedNow = () => queueTable.started.slice();
const undoDiff = (was, now) => ft("jobChanged", was, now);
function undoEdit(dir) {
  const step = actionTaken(dir < 0 ? "edit.undone" : "edit.redone");
  return inTurn(() => undoStep(dir, step));
}
async function undoStep(dir, step) {
  const from = dir < 0 ? undo.up : undo.re,
    to = dir < 0 ? undo.re : undo.up,
    e = from[from.length - 1];
  const edit = e && e.op,
    refuse = (refused, isError) => {
      step.notDone({ edit, refused });
      return st(refused, isError);
    };
  if (!e) return refuse(dir < 0 ? "nothing to undo" : "nothing to redo");
  if (e.copy) {
    await (dir < 0 ? copyTakenBack : copyMadeAgain)(e.copy, step);
    if (from.at(-1) === e) to.push(from.pop());
    editButtons();
    return;
  }
  const now = (openScan && openScan.job) || "";
  const { changed, refusal, isLeft } = await orNotDone(step, QUEUE_NOT_READ, async () => {
    const changed = await undoDiff(e.text, now);
    if (!(await confirmedFramesQueued(changed, step))) return { isLeft: true };
    const refusal = await queueCallUntilInputHolds(
      "undoRefusal",
      () => JSON.stringify({ ...qPage(), changed, before: e.started || [], dir }),
      (r) => r.text,
    );
    return { changed, refusal };
  });
  if (isLeft) return step.notDone({ edit });
  if (refusal) return refuse(refusal, 1);
  const here = await undoSnap(e.op, e.nums),
    was = frame(sel),
    boxesBefore = frameBoxes();
  let r;
  try {
    r = await editOf(step, "framesSet", await probesNow(e.text));
  } catch (err) {
    if (!step.isOfTheOpenScan()) return step.notDone({ edit });
    return refuse(textForUser(err, dir < 0 ? "this edit could not be undone" : "this edit could not be redone"), 1);
  }
  const framesReadAfterTheStep = async () => {
    while (qStale()) await qSync();
    if (!step.isOfTheOpenScan()) return;
    from.pop();
    if (here) {
      here.started = startedNow();
      to.push(here);
    }
    for (const n of changed) rescan.add(n);
    await framesReadAfterAnEdit();
  };
  await boxesChangedSince(boxesBefore, changed, step, framesReadAfterTheStep, (boxes) => {
    const areBoxesRead = boxes.after !== NOT_READ,
      framesMoved = areBoxesRead ? framesIn(boxes.before, boxes.after) : changed,
      isChanged = framesMoved.length > 0 || !areBoxesRead,
      line = step.done({ edit, ...boxes, changed: isChanged }, framesMoved.map((n) => latestBoxLine(n, step.scanId)));
    if (line) boxesAreSetBy(line, step.scanId, framesMoved);
  });
  if (!step.isOfTheOpenScan()) return;
  if (!frame(sel) && was && frames.length) await nearest(was);
  st("");
  await printSync();
  await putJob();
  drawStrip();
  jobs();
  maybeStart();
  editButtons();
  if (frame(sel)) pick(sel);
  return r;
}
const probesNow = (t) => ft("jobWithProbes", t, probeOn());
const nearest = (f) =>
  queueCallUntilInputHolds(
    "nearest",
    () => JSON.stringify({ frames: frames.map((o) => [o.x, o.w]), f: [f.x, f.w] }),
    (i) => (sel = frames[i].n),
  );
