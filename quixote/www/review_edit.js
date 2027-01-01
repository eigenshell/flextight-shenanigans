// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let lastEditStep = Promise.resolve();
function inTurn(fn) {
  const p = lastEditStep.then(fn);
  lastEditStep = p.catch(() => {});
  return p;
}
async function framesReadAfterAnEdit() {
  frames = (await ft("jobJson", meta)).frames;
  sortFrames();
}
async function afterEdit(r) {
  const selectionRetired = !frame(sel) && r && r.n && frame(r.n[0]);
  if (selectionRetired) sel = r.n[0];
  drawStrip();
  jobs();
  if (!pvOpen()) await putJob();
  drawStrip();
  jobs();
  maybeStart();
  await printSync();
  if (selectionRetired) pick(sel);
  return r;
}
const FRAME_EDITS_THE_ENGINE_EXPLAINS = /^frame(Box|Add|Split|Merge)$/;
const frameEditWhy = (e) =>
  e && FRAME_EDITS_THE_ENGINE_EXPLAINS.test(e.op) ? e.message : textForUser(e, "this edit could not be made: nothing changed");
function throwIfNotOpen(action) {
  if (!action.isOfTheOpenScan()) throw new Error("another scan was opened first");
}
async function editOf(action, op, ...args) {
  await ft("frameLabels", frameLabels());
  throwIfNotOpen(action);
  const edited = await ft(op, ...args);
  throwIfNotOpen(action);
  return edited;
}
const touchedAlreadyCut = (touched) => touched.filter((n) => framesWithDngInLibrary.includes(n));
async function boxesChangedSince(before, numbersOfTheEdit, action, readFrames, log) {
  try {
    await readFrames();
  } catch (e) {
    log({ before: NOT_READ, after: NOT_READ });
    throw e;
  }
  log(action.isOfTheOpenScan() ? changedBoxes(before, frameBoxes(), numbersOfTheEdit) : { before: NOT_READ, after: NOT_READ });
}
const framesIn = (...boxesByFrame) => [...new Set(boxesByFrame.flatMap((boxes) => (boxes === NOT_READ ? [] : Object.keys(boxes).map(Number))))];
function doEdit(op, touched, run, action, fieldsOf) {
  return inTurn(async () => {
    const snap = await undoSnap(op, touched),
      before = frameBoxes(),
      causes = (touched || []).map((n) => latestBoxLine(n, action.scanId));
    let r;
    try {
      r = await run();
      throwIfNotOpen(action);
    } catch (e) {
      if (!action.isOfTheOpenScan()) return void action.notDone({}, causes);
      const refused = frameEditWhy(e);
      action.notDone({ refused }, causes);
      return st(refused, 1);
    }
    if (snap && !touched) snap.nums = r.n.slice();
    for (const n of touchedAlreadyCut(touched || [])) {
      rescan.add(n);
      dec[n] = fitsTheFolder(n) ? "confirmed" : "pending";
    }
    await boxesChangedSince(before, touched || r.n, action, framesReadAfterAnEdit, (boxes) => {
      const edit = action.done(fieldsOf(r, boxes), causes);
      if (edit) boxesAreSetBy(edit, action.scanId, [...r.n, ...framesIn(boxes.before, boxes.after)]);
    });
    if (!action.isOfTheOpenScan()) return;
    await afterEdit(r);
    if (action.isOfTheOpenScan()) await undoPush(snap);
    return r;
  });
}
async function crop(f, b, edge) {
  const move = actionTaken("frame.moved", { frame: f.n, edge, from: frameBox(f), to: frameBox(b) }),
    answers = [],
    moveNotDone = (fields) => {
      const now = move.isOfTheOpenScan() && frame(f.n);
      move.notDone({ ...(now && { from: frameBox(now) }), ...fields }, [latestBoxLine(f.n, move.scanId), ...answers]);
    };
  await confirmedFramesQueued([f.n], move);
  if (started(f) && !rescan.has(f.n)) {
    if (!sayUnlessItFitsTheFolder(f.n)) {
      moveNotDone({ refused: whyItDoesNotFitTheFolder(f.n) });
      return drawBig();
    }
    const { answer, answeredBy } = await ask(
      "Frame " +
        frameLabel(f.n) +
        " is already " +
        (stateOf(f) === "done" ? "scanned" : stateOf(f)) +
        ". A new crop needs a rescan.",
    );
    answers.push(scanLog(move.scanId, "rescan.answered", { frame: f.n, by: answeredBy, answer }));
    if (answer !== "rescan") {
      moveNotDone();
      return drawBig();
    }
  }
  return inTurn(() => cropNow(f, b, move, answers));
}
async function boxTheEngineKept(n) {
  return frameBox((await ft("jobJson", meta)).frames.find((f) => f.n === n));
}
function logTheMove(move, { n, from, asked, kept }, causes) {
  const isKept = !isSameBox(kept, asked),
    fields = { from, kept: isKept ? kept : undefined };
  if (isSameBox(from, kept)) move.notDone(fields, causes);
  else boxesAreSetBy(move.done(fields, causes), move.scanId, [n]);
}
async function cropNow(f, b, move, answers) {
  const snap = await undoSnap("crop", [f.n]),
    now = move.isOfTheOpenScan() ? frame(f.n) : undefined,
    from = frameBox(now || f),
    causes = [latestBoxLine(f.n, move.scanId), ...answers],
    refuse = (e) => {
      st(frameEditWhy(e), 1);
      drawBig();
    };
  try {
    await editOf(move, "frameBox", f.n, [b.x, b.y, b.w, b.h], meta);
  } catch (e) {
    if (!move.isOfTheOpenScan()) return move.notDone({ from }, causes);
    move.notDone({ from, refused: frameEditWhy(e) }, causes);
    return refuse(e);
  }
  try {
    const kept = await boxTheEngineKept(f.n).catch(() => NOT_READ);
    if (!now || !move.isOfTheOpenScan()) return move.notDone({ from }, causes);
    logTheMove(move, { n: f.n, from, asked: frameBox(b), kept }, causes);
    boxesKeptByTheEngine.set(now, kept);
    const isRescanAnswered = answers.length > 0;
    if (isRescanAnswered) {
      rescan.add(f.n);
      decisionTaken(f.n, "confirmed");
    }
    Object.assign(now, { x: b.x, y: b.y, w: b.w, h: b.h });
    sortFrames();
    if (!pvOpen()) await putJob();
    bigPrint = null;
    await drawBig();
    drawStrip();
    jobs();
    maybeStart();
    if (move.isOfTheOpenScan()) await undoPush(snap);
  } catch (e) {
    refuse(e);
  }
}
const framesOfEdit = (touched, r) => [...new Set([...touched, ...r.n])];
async function splitFrame() {
  const f = frame(sel),
    split = actionTaken("frame.split", { frames: f && [f.n] });
  if (!f) {
    split.notDone();
    return;
  }
  if (!(await confirmedFramesQueued([f.n], split))) return split.notDone();
  if (jobOf(f.n)) {
    split.notDone({ refused: inRunSaid(f) }, [latestBoxLine(f.n)]);
    return st(inRunSaid(f), 1);
  }
  const at = await orNotDone(split, "this edit could not be made: nothing changed", () =>
    ft("splitCut", f.x, f.w, splitCutPreviewPx, lastFrameTap ? lastFrameTap.n : NaN, lastFrameTap ? lastFrameTap.x : NaN, f.n));
  const cutInTwo = async () => {
    const paper = paperOf(f.n),
      cut = await editOf(split, "frameSplit", f.n, at, meta);
    for (const n of cut.n) if (n !== f.n) await newFrameTakesPaper(n, paper);
    return cut;
  };
  const r = await doEdit("split", [f.n], cutInTwo,
    split,
    (r, boxes) => ({ frames: framesOfEdit([f.n], r), at, ...boxes }),
  );
  if (r) st("");
}
async function mergeNext() {
  const f = frame(sel),
    i = frames.indexOf(f),
    next = f && frames[i + 1],
    merge = actionTaken("frame.merged", { frames: [f, next].filter(Boolean).map(({ n }) => n) });
  if (!f) {
    merge.notDone();
    return;
  }
  if (!next) {
    const refused = frameSaid(f.n) + " is the last frame: nothing to merge";
    merge.notDone({ refused }, [latestBoxLine(f.n)]);
    return st(refused, 1);
  }
  const both = [f.n, next.n];
  if (!(await confirmedFramesQueued(both, merge))) return merge.notDone();
  for (const n of both) {
    const o = frame(n);
    if (o && jobOf(n)) {
      merge.notDone({ refused: inRunSaid(o) }, both.map((other) => latestBoxLine(other)));
      return st(inRunSaid(o), 1);
    }
  }
  const r = await doEdit("merge", both, () =>
    editOf(merge, "frameMerge", f.n, meta),
    merge,
    (r, boxes) => ({ frames: framesOfEdit(both, r), ...boxes }),
  );
  if (r) st("");
}
const ask = (q) =>
  new Promise((y) => {
    const d = $("dlg");
    $("dq").textContent = q;
    d.showModal();
    const leftWithoutAnAnswer = () => asActor("page", () => done("cancel"));
    addEventListener("hashchange", leftWithoutAnAnswer);
    const done = (v) => {
      removeEventListener("hashchange", leftWithoutAnAnswer);
      d.close();
      d.onkeydown = null;
      y({ answer: v, answeredBy: actedBy() });
    };
    $("dr").onclick = () => done("rescan");
    $("dk").onclick = () => done("keep");
    $("dx").onclick = () => done("cancel");
    d.oncancel = (e) => {
      e.preventDefault();
      asActor("key", () => done("cancel"));
    };
    d.onkeydown = (e) => {
      const k = e.key.toLowerCase();
      if (k === "r") asActor("key", () => done("rescan"));
      else if (k === "k") asActor("key", () => done("keep"));
    };
  });
function editButtons() {
  const f = frame(sel),
    inOpenTask = !!f && !!jobOf(f.n),
    i = frames.indexOf(f),
    n = frames[i + 1];
  $("sp").disabled = !f || inOpenTask;
  $("mg").disabled = !f || inOpenTask || !n || !!jobOf(n.n);
  $("un").disabled = !undo.up.length;
  $("rd").disabled = !undo.re.length;
  copyButtonShow($("keys"), copyFacts);
}
