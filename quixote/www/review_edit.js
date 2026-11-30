// SPDX-License-Identifier: GPL-2.0-or-later
// The frames' edits (crop, split, merge, a frame drawn), one at a time.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// edits, undos and redos one at a time, in the order asked: each one's
// snapshot, engine op, job and undo push are done before the next one
// reads the job
let editQ = Promise.resolve();
function inTurn(fn) {
  const p = editQ.then(fn);
  editQ = p.catch(() => {});
  return p;
}
// after an edit: the page's frames from the engine's job (its strip order),
// the plan and the screen — the crop's path, for every op
async function afterEdit(r) {
  frames = (await ft("jobJson", meta)).frames;
  sortFrames();
  // the selected frame gone (a merge retires one): the op's kept number
  const moved = !frame(sel) && r && r.n && frame(r.n[0]);
  if (moved) sel = r.n[0];
  drawStrip();
  jobs();
  if (!pvOpen()) await putJob();
  drawStrip();
  jobs();
  maybeStart();
  await printSync();
  if (moved) pick(sel);
  return r;
}
// a number the edit touched that has been cut already: it needs its own
// window (the queued or done window's data is never cut again for it)
const rescanOf = (touched) => touched.filter((n) => landed.includes(n));
// every op runs through here, in turn: one snapshot before it, one push
// after its job is the scan's.
// touched null: the numbers the op made (an add's)
function doEdit(op, touched, run) {
  return inTurn(async () => {
    const snap = await undoSnap(op, touched);
    let r;
    try {
      r = await run();
    } catch (e) {
      return st(e.message, 1);
    }
    if (snap && !touched) snap.nums = r.n.slice();
    for (const n of rescanOf(touched || [])) {
      rescan.add(n);
      dec[n] = "confirmed";
    }
    await afterEdit(r);
    undoPush(snap);
    return r;
  });
}
// a crop: the job's window, kept (the scan's job); a frame already in a
// scan asks first
async function crop(f, b) {
  if (started(f) && !rescan.has(f.n)) {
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
// the crop, in turn with the other edits
async function cropNow(f, b) {
  // no job in the scan yet (the live preview writes it at its end): the
  // crop goes on, with no undo entry (the stream's job is not a snapshot)
  const snap = await undoSnap("crop", [f.n]);
  // the engine cuts the frame again; the scan's job keeps the window (at
  // the preview's end while it runs: putJob then)
  try {
    await ft("frameBox", f.n, [b.x, b.y, b.w, b.h], meta);
    Object.assign(f, { x: b.x, y: b.y, w: b.w, h: b.h });
    sortFrames(); // the engine's job order moved with the crop
    if (!pvOpen()) await putJob();
    bigPrint = null;
    await drawBig();
    drawStrip();
    jobs();
    maybeStart();
    undoPush(snap);
  } catch (e) {
    st(e.message, 1);
    drawBig();
  }
}
// the selected frame split at the split line (else its middle along): two
// USER frames touching there, the upper keeping the number
async function splitFrame() {
  const f = frame(sel);
  if (!f) return;
  // a frame in an open task is not touched: stop or unconfirm it first
  if (jobOf(f.n)) return st(RUN(f), 1);
  // the split line (hover), else the last tap on it (touch), else the
  // middle along
  const inside = (x) => x > f.x && x < f.x + f.w,
    at = inside(cutAt)
      ? cutAt
      : tapAt && tapAt.n === f.n && inside(tapAt.x)
        ? tapAt.x
        : f.x + f.w / 2;
  const r = await doEdit("split", [f.n], () =>
    ft("frameSplit", f.n, at, meta),
  );
  if (r) st("");
}
// the selected frame merged with the next one in strip order: one USER
// frame, their union (the gap between them included, no question asked)
async function mergeNext() {
  const f = frame(sel);
  if (!f) return;
  const i = frames.indexOf(f),
    next = frames[i + 1];
  if (!next) return st("frame " + f.n + " is the last frame: nothing to merge", 1);
  // neither frame may be in an open task
  for (const n of [f.n, next.n]) {
    const o = frame(n);
    if (o && jobOf(n)) return st(RUN(o), 1);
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
// the edit buttons: a frame must be selected; split and merge also need it
// out of an open task; undo and redo need a stack
function editButtons() {
  const f = frame(sel),
    open = !!f && !!jobOf(f.n),
    i = frames.indexOf(f),
    n = frames[i + 1];
  $("sp").disabled = !f || open;
  $("mg").disabled = !f || open || !n || !!jobOf(n.n);
  $("un").disabled = !undo.up.length;
  $("rd").disabled = !undo.re.length;
}
