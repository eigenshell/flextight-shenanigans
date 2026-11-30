// SPDX-License-Identifier: GPL-2.0-or-later
// The edits' undo and redo stacks (tab memory only).
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// this scan's undo and redo stacks (tab memory only, plan Q3): one entry
// per edit, the job text and the page's sets before it (the buttons and
// the keys read them from here on)
const UNDO_MAX = 50,
  UNDO_BYTES = 192 * 1024;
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
const undoCount = (u = undo) => u.up.length + u.re.length;
const undoBytes = (u = undo) =>
  [...u.up, ...u.re].reduce((n, e) => n + e.text.length + 48, 0);
// the oldest goes until both caps hold (the undo stack's bottom first;
// the bytes cap keeps the stack's tab memory small)
function undoTrim(u = undo) {
  while (undoCount(u) > UNDO_MAX || (undoBytes(u) > UNDO_BYTES && undoCount(u) > 1)) {
    (u.up.length ? u.up : u.re).shift();
  }
}
function undoPush(e) {
  if (!e) return;
  undo.re = []; // a new edit drops what could be redone
  e.started = startedNow();
  undo.up.push(e);
  undoTrim();
  editButtons();
}
function undoClear() {
  undo = { up: [], re: [] };
  editButtons();
}
// a number's state now, also when the frame itself is gone (a merge
// retires one): queued, scanning or done means the edit is settled
const startedN = (n) =>
  scanning.has(n) || landed.includes(n) || !!jobOf(n);
// every number started now: an undo entry's "since the edit" is the rest
const startedNow = () =>
  [...new Set([...frames.map((f) => f.n), ...landed, ...scanning])]
    .filter(startedN)
    .sort((a, b) => a - b);
// a job text's frames: number -> "type|window|include" (the numbers,
// types and windows an undo compares; mm, as the file has them)
function jobFrames(t) {
  const o = {};
  let n = 0;
  for (const l of t.split("\n")) {
    const h = l.match(/^\[frame (\d+)\]$/);
    if (h) {
      n = +h[1];
      o[n] = { type: "", box: "", inc: "yes" };
      continue;
    }
    if (!n) continue;
    const m = l.match(/^(type|window|include) = ([^#]*)/);
    if (m) o[n][m[1] === "window" ? "box" : m[1]] = m[2].trim();
  }
  return o;
}
const frameWord = (f) => f.type + "|" + f.box + "|" + f.inc;
// the numbers whose box, type or presence differ between two job texts
function undoDiff(was, now) {
  const a = jobFrames(was),
    b = jobFrames(now),
    changed = [];
  for (const n of new Set([...Object.keys(a), ...Object.keys(b)].map(Number))) {
    if (!a[n] || !b[n] || frameWord(a[n]) !== frameWord(b[n])) changed.push(n);
  }
  return changed;
}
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
  const changed = undoDiff(e.text, now);
  // a frame the entry would change that is queued, scanning or done since
  // the edit: refused, the entry stays (and the rescan loop below is not
  // reached: the step never happens). Started before the entry was pushed,
  // or set for a rescan: the step makes it a rescan, as the edit did
  const before = new Set(e.started || []);
  for (const n of changed) {
    if (startedN(n) && !before.has(n) && !rescan.has(n)) {
      return st(
        "frame " +
          n +
          " is " +
          (landed.includes(n) ? "done" : "queued") +
          " since: " +
          (dir < 0 ? "undo" : "redo") +
          " would change it",
        1,
      );
    }
  }
  const here = await undoSnap(e.op, e.nums),
    was = frame(sel);
  let r;
  try {
    r = await ft("framesSet", peeksNow(e.text));
  } catch (err) {
    return st(err.message, 1);
  }
  from.pop();
  if (here) {
    here.started = startedNow();
    to.push(here);
  }
  for (const n of changed) rescan.add(n);
  frames = (await ft("jobJson", meta)).frames;
  sortFrames();
  // the selected frame gone (an undone split's part): the nearest one
  if (!frame(sel) && was && frames.length) sel = nearest(was).n;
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
// peekOf): an undo entry keeps the peek keys of its time, the per-frame
// settings are the scan's and no undo step changes them
const peeksNow = (t) =>
  t
    .split("\n")
    .filter((l) => !/^peek = /.test(l))
    .map((l) => {
      const h = l.match(/^\[frame (\d+)\]$/);
      return h && peekOf(+h[1]) ? l + "\npeek = yes" : l;
    })
    .join("\n");
// the frame whose middle along is nearest f's
const nearest = (f) =>
  frames.reduce((b, o) =>
    Math.abs(o.x + o.w / 2 - f.x - f.w / 2) <
    Math.abs(b.x + b.w / 2 - f.x - f.w / 2)
      ? o
      : b,
  );
