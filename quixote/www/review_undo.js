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
  while (qStale()) await qSync();
  undo.re = [];
  e.started = startedNow();
  undo.up.push(e);
  await undoTrim();
  editButtons();
}
function undoClear() {
  undo = { up: [], re: [] };
  editButtons();
}
const startedNow = () => queueTable.started.slice();
const undoDiff = (was, now) => ft("jobChanged", was, now);
const undoEdit = (dir) => inTurn(() => undoStep(dir));
async function undoStep(dir) {
  const from = dir < 0 ? undo.up : undo.re,
    to = dir < 0 ? undo.re : undo.up,
    e = from[from.length - 1];
  if (!e) return st(dir < 0 ? "nothing to undo" : "nothing to redo");
  const now = (openScan && openScan.job) || "";
  const changed = await undoDiff(e.text, now);
  const refusal = await queueCallUntilInputHolds(
    "undoRefusal",
    () => JSON.stringify({ ...qPage(), changed, before: e.started || [], dir }),
    (r) => r.text,
  );
  if (refusal) return st(refusal, 1);
  const here = await undoSnap(e.op, e.nums),
    was = frame(sel);
  let r;
  try {
    r = await ft("framesSet", await probesNow(e.text));
  } catch (err) {
    return st(textForUser(err, dir < 0 ? "this edit could not be undone" : "this edit could not be redone"), 1);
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
const probesNow = (t) =>
  ft(
    "jobWithProbes",
    t,
    Object.entries(frameProbeOverride).flatMap(([n, v]) => [+n, v ? 1 : 0]),
    probeOn() ? 1 : 0,
  );
const nearest = (f) =>
  queueCallUntilInputHolds(
    "nearest",
    () => JSON.stringify({ frames: frames.map((o) => [o.x, o.w]), f: [f.x, f.w] }),
    (i) => (sel = frames[i].n),
  );
