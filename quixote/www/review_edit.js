// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let lastEditStep = Promise.resolve();
function inTurn(fn) {
  const p = lastEditStep.then(fn);
  lastEditStep = p.catch(() => {});
  return p;
}
async function afterEdit(r) {
  frames = (await ft("jobJson", meta)).frames;
  sortFrames();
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
const touchedAlreadyCut = (touched) => touched.filter((n) => framesWithDngInLibrary.includes(n));
function doEdit(op, touched, run) {
  return inTurn(async () => {
    const snap = await undoSnap(op, touched);
    let r;
    try {
      r = await run();
    } catch (e) {
      return st(frameEditWhy(e), 1);
    }
    if (snap && !touched) snap.nums = r.n.slice();
    for (const n of touchedAlreadyCut(touched || [])) {
      rescan.add(n);
      dec[n] = fitsTheFolder(n) ? "confirmed" : "pending";
    }
    await afterEdit(r);
    await undoPush(snap);
    return r;
  });
}
async function crop(f, b) {
  while (qStale()) await qSync();
  if (started(f) && !rescan.has(f.n)) {
    if (!sayUnlessItFitsTheFolder(f.n)) return drawBig();
    const a = await ask(
      "Frame " +
        f.n +
        " is already " +
        (stateOf(f) === "done" ? "scanned" : stateOf(f)) +
        ". A new crop needs a rescan.",
    );
    if (a !== "rescan") return drawBig();
    rescan.add(f.n);
    dec[f.n] = "confirmed";
    scanSave();
  }
  return inTurn(() => cropNow(f, b));
}
async function cropNow(f, b) {
  const snap = await undoSnap("crop", [f.n]);
  try {
    await ft("frameBox", f.n, [b.x, b.y, b.w, b.h], meta);
    Object.assign(f, { x: b.x, y: b.y, w: b.w, h: b.h });
    sortFrames();
    if (!pvOpen()) await putJob();
    bigPrint = null;
    await drawBig();
    drawStrip();
    jobs();
    maybeStart();
    await undoPush(snap);
  } catch (e) {
    st(frameEditWhy(e), 1);
    drawBig();
  }
}
async function splitFrame() {
  const f = frame(sel);
  if (!f) return;
  if (jobOf(f.n)) return st(inRunSaid(f), 1);
  const at = await ft("splitCut", f.x, f.w, splitCutPreviewPx, lastFrameTap ? lastFrameTap.n : NaN, lastFrameTap ? lastFrameTap.x : NaN, f.n);
  const r = await doEdit("split", [f.n], () =>
    ft("frameSplit", f.n, at, meta),
  );
  if (r) st("");
}
async function mergeNext() {
  const f = frame(sel);
  if (!f) return;
  const i = frames.indexOf(f),
    next = frames[i + 1];
  if (!next) return st("frame " + f.n + " is the last frame: nothing to merge", 1);
  for (const n of [f.n, next.n]) {
    const o = frame(n);
    if (o && jobOf(n)) return st(inRunSaid(o), 1);
  }
  const r = await doEdit("merge", [f.n, next.n], () =>
    ft("frameMerge", f.n, meta),
  );
  if (r) st("");
}
const ask = (q) =>
  new Promise((y) => {
    const d = $("dlg");
    $("dq").textContent = q;
    d.showModal();
    const done = (v) => {
      d.close();
      d.onkeydown = null;
      y(v);
    };
    $("dr").onclick = () => done("rescan");
    $("dk").onclick = () => done("keep");
    $("dx").onclick = () => done("cancel");
    d.oncancel = (e) => {
      e.preventDefault();
      done("cancel");
    };
    d.onkeydown = (e) => {
      const k = e.key.toLowerCase();
      if (k === "r") done("rescan");
      else if (k === "k") done("keep");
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
}
