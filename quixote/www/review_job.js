// SPDX-License-Identifier: GPL-2.0-or-later
// The scan's job: the frames' windows planned and kept in scan.json.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// a job the user's edits built: a user frame, or a number retired
// (next_frame is above every number the frames use)
function isStructural(t) {
  let highest = 0,
    next = 0,
    user = false;
  for (const l of t.split("\n")) {
    const h = l.match(/^\[frame (\d+)\]/);
    if (h) highest = Math.max(highest, +h[1]);
    const ty = l.match(/^type = (\w+)/);
    if (ty && ty[1] === "user") user = true;
    const x = l.match(/^next_frame = (\d+)/);
    if (x) next = +x[1];
  }
  return user || next > highest + 1;
}
// the scan's job: the page's (it differs from the detected frames): its
// windows (crops) onto the replayed frames; else the page writes it
async function ownJob() {
  const j = scan.job,
    pj = scan.detected;
  if (j && j !== pj)
    try {
      if (isStructural(j)) {
        // the user's frames, cut again from the replayed rows; the plan is
        // the page's (putJob writes the job back, unchanged)
        await ft("framesSet", j);
        frames = (await ft("jobJson", meta)).frames;
        sortFrames();
        await putJob();
        await printSync();
        jobPut = 1;
        return;
      }
      await ft("streamWindows", j);
      await ft("planLoad", j);
      jobPut = 1;
      return;
    } catch (e) {
      st("job: " + e.message, 1);
    }
  await putJob();
}
// the scan's job: its frames planned (ft_share_plan_sizes: skipped 0);
// not while the preview is still coming (its end writes it)
async function putJob() {
  if (!frames.length) return;
  sortFrames(); // the engine's job order: ftw_plan is positional
  if (pvOpen()) {
    jobDirty = 1;
    return;
  }
  const sz = frames.map((f) => (dec[f.n] === "skipped" ? 0 : pxOf(f.n))),
    pk = frames.map((f) => peekOf(f.n));
  if (!sz.some((x) => x > 0)) return;
  try {
    const r = await ft("plan", sz, pk);
    // read back from its text (0.001 mm, as the job keeps it): the
    // queue's tasks as a reload would plan them
    await ft("planLoad", r.text);
    if (!scan) return;
    scan.job = r.text;
    scanPrune();
    scanSave();
    jobPut = 1;
    jobDirty = 0;
  } catch (e) {
    st("job: " + e.message, 1);
  }
}
// frames ns planned (the rest skipped): each frame's depth of field
async function planFor(ns) {
  sortFrames(); // as putJob: one size per frame, by position
  const r = await ft(
    "plan",
    frames.map((f) => (ns.includes(f.n) ? pxOf(f.n) : 0)),
    frames.map((f) => peekOf(f.n)),
  );
  // read back from its text (0.001 mm, as the job keeps it): the
  // queue's tasks as a reload would plan them
  await ft("planLoad", r.text);
  const j = await ft("jobJson", meta),
    ds = {};
  for (const f of j.frames) if (f.group) ds[f.n] = f.dof;
  return ds;
}
