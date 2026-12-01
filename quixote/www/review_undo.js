// SPDX-License-Identifier: GPL-2.0-or-later
// The edits' undo and redo stacks (tab memory only).
// A part of the review screen: review.js lists the parts.
"use strict";

// this scan's undo and redo stacks (tab memory only, plan Q3): one entry
// per edit, the job text and the page's sets before it (the buttons and
// the keys read them from here on; their caps: the engine's undoTrim)
let undo = { up: [], re: [] };
// one entry: the scan's job text before the edit, and the op, numbers
// and time; the page's own sets are not in it (the rescan set is rebuilt
// from the difference)
async function undoSnap(op, nums) {
  if (!ctl() || !scan) return null;
  const text = scan.job;
  if (!text) return null;
  return {
    text,
    op,
    nums: (nums || []).slice(),
    when: new Date().toISOString().slice(0, 19) + "Z",
  };
}
// the oldest goes until both caps hold (the undo stack's bottom first;
// the bytes cap keeps the stack's tab memory small): the engine's
// (qx_queue.c "undoTrim", QX_QUEUE_UNDO_MAX and _BYTES)
const undoTrim = (u = undo) =>
  onNow(
    "undoTrim",
    () => JSON.stringify({ up: u.up.map((e) => e.text.length), re: u.re.map((e) => e.text.length) }),
    (r) => {
      u.up.splice(0, r.up);
      u.re.splice(0, r.re);
    },
  );
async function undoPush(e) {
  if (!e) return;
  while (qStale()) await qSync();
  undo.re = []; // a new edit drops what could be redone
  e.started = startedNow();
  undo.up.push(e);
  await undoTrim();
  editButtons();
}
function undoClear() {
  undo = { up: [], re: [] };
  editButtons();
}
// every number started now (queued, scanning or done: the edit is
// settled), also when the frame itself is gone (a merge retires one): an
// undo entry's "since the edit" is the rest (qt: read it fresh)
const startedNow = () => qt.started.slice();
// the numbers whose box, type or presence differ between two job texts
// (the engine's qx_job_text.c: each frame's type and window, mm
// as the file has them) -> a promise of the list
const undoDiff = (was, now) => ft("jobChanged", was, now);
// one step back (-1) or forward (1): the entry's job text onto the page and
// the engine, the current state onto the other stack; in turn with the edits
const undoEdit = (dir) => inTurn(() => undoStep(dir));
async function undoStep(dir) {
  const from = dir < 0 ? undo.up : undo.re,
    to = dir < 0 ? undo.re : undo.up,
    e = from[from.length - 1];
  if (!e) return st(dir < 0 ? "nothing to undo" : "nothing to redo");
  const now = (scan && scan.job) || "";
  // the numbers this step changes: they are planned in a window of their
  // own and confirmed again (their old cut is not theirs any more)
  const changed = await undoDiff(e.text, now);
  // a frame the entry would change that is queued, scanning or done since
  // the edit: refused, the entry stays (and the rescan loop below is not
  // reached: the step never happens). Started before the entry was pushed,
  // or set for a rescan: the step makes it a rescan, as the edit did
  // (the engine's qx_queue.c "undoRefusal")
  const no = await onNow(
    "undoRefusal",
    () => JSON.stringify({ ...qPage(), changed, before: e.started || [], dir }),
    (r) => r.text,
  );
  if (no) return st(no, 1);
  const here = await undoSnap(e.op, e.nums),
    was = frame(sel);
  let r;
  try {
    r = await ft("framesSet", await peeksNow(e.text));
  } catch (err) {
    return st(err.message, 1);
  }
  while (qStale()) await qSync();
  from.pop();
  if (here) {
    here.started = startedNow();
    to.push(here);
  }
  for (const n of changed) rescan.add(n);
  frames = (await ft("jobJson", meta)).frames;
  sortFrames();
  // the selected frame gone (an undone split's part): the nearest one
  if (!frame(sel) && was && frames.length) await nearest(was);
  st("");
  await putJob();
  drawStrip();
  jobs();
  maybeStart();
  editButtons();
  await printSync();
  if (frame(sel)) pick(sel);
  return r;
}
// a job text with each frame's peek as the scan has it (the page's
// peekOf: fpeek's, else peekOn's), by the engine (qx_job_text.c): an
// undo entry keeps the peek keys of its time, the per-frame settings are
// the scan's and no undo step changes them -> a promise of the text
const peeksNow = (t) =>
  ft(
    "jobWithPeeks",
    t,
    Object.entries(fpeek).flatMap(([n, v]) => [+n, v ? 1 : 0]),
    peekOn() ? 1 : 0,
  );
// the frame whose middle along is nearest f's, selected (the engine's
// qx_queue.c "nearest")
const nearest = (f) =>
  onNow(
    "nearest",
    () => JSON.stringify({ frames: frames.map((o) => [o.x, o.w]), f: [f.x, f.w] }),
    (i) => (sel = frames[i].n),
  );
