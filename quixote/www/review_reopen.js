// SPDX-License-Identifier: GPL-2.0-or-later
// A scan opened again from this browser's copy: its preview replayed,
// its scanned windows' frames written from their spools.
// A part of the review screen: review.js lists the parts.
"use strict";

// the scan's preview from this browser's copy (stream.js) -> frames (the
// preview replayed through the streaming detector: the same frames it
// showed), decisions, prints; the frames written from the scan's record.
// None here but the scan has its detected frames: another browser holds
// it, or storage was cleared; with work left it is scanned again
// (recover), else said
async function load() {
  const s = cur;
  const w = await SD.whole(sdOpen(s, "strip"));
  if (s !== cur || !scan) return;
  await scanLanded();
  if (s !== cur || !scan) return;
  const pj = scan.detected,
    job = scan.job;
  const p = w.p,
    raw = p && p.raw,
    cal = p && p.cal(),
    faul = p && p.faul,
    mt = p && p.head;
  if (!raw || !cal) {
    if (pj && job && (await recover(s, job))) return;
    $("again").hidden = !!pvOpen();
    // none coming either: the writers waiting for it are told
    if (!pvOpen()) pvSay("the scan's preview is not in this browser");
    if (pj) st("preview: " + w.m, 1);
    else if (!$("rst").classList.contains("err")) st("no preview yet");
    return;
  }
  meta = metaOf(mt);
  await edits();
  if (s !== cur) return;
  const row = +(meta.match(/^px=(\d+)/m) || [0, 666])[1] * 6;
  try {
    await ft("streamBegin", cal, meta, faul, slideOf());
    const a = await ft(
        "streamFeed",
        raw.subarray(0, raw.length - (raw.length % row)),
      ),
      b = await ft("streamEnd");
    sv.grid = a.grid || b.grid;
    pvOk = 1;
    pvSay();
  } catch (e) {
    pvSay("the scan's preview: " + e.message);
    return st("preview: " + e.message, 1);
  }
  frames = (await ft("jobJson", meta)).frames;
  await ownJob();
  if (s !== cur) return;
  frames = (await ft("jobJson", meta)).frames;
  gridNote();
  pvImg = await bar(raw, cal);
  // its raw moved to the worker (bar): the copy here let go
  SD.drop(w.td);
  // the scanned windows: their frames not written (the scan's record)
  // written from the window's spool while it is here (rule 6: per record)
  const ws = await winFiles(s);
  if (s !== cur) return;
  for (const [n] of ws) wins.add(n);
  const have = await spoolSweep(s, ws).catch(() => new Set());
  if (s !== cur) return;
  for (const [n, id, b] of ws) if (have.has(n)) spoolWrite(s, n, id, b);
  // the frames from the preview
  drawStrip();
  jobs();
  while (qStale()) await qSync();
  const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
  if (first) await pick(first.n);
  st("");
}
// S5: this scan's spools (stream.js) -> the names still here. Removed:
// those of ended tasks that are not a scanned window (ws) with a frame
// not written (the scan's record: landed); a task the box still works on keeps
// its own (followed from it); the preview's stays. Best effort
async function spoolSweep(s, ws) {
  // which stay: the engine's (qx_queue.c "spoolSweep")
  const spools = (await SD.list(s)).map(([name, id, boot]) => [name, id, boot]);
  return onNow(
    "spoolSweep",
    () =>
      JSON.stringify({
        spools,
        boot: lastQ.boot,
        tasks: lastQ.tasks.map((x) => [x.id, x.state]),
        wholes: ws,
        landed,
      }),
    (r) => {
      if (!spoolKeep) for (const n of r.gone) SD.remove(s, n);
      return new Set(r.have);
    },
  );
}
// a scanned window's frames not written yet, written from its spool here
// (rule 6: recovery per record; boot: the run its task id is of); those
// it cannot write stay to retry
function spoolWrite(s, name, id, boot) {
  const fr = framesOf(name).filter((n) => !landed.includes(n));
  if (!fr.length) return;
  wrFollow(s, name, id, fr, SD.open(Object.assign(sdOpen(s, name), { keep: false })), boot);
  const fin = wrFin.get(wrKey(name, boot, id));
  if (fin)
    fin.then(() => {
      if (s !== cur) return;
      for (const n of fr) if (!landed.includes(n) && dec[n] === "confirmed") failed.add(n);
      drawMarks();
      jobs();
    });
}
// this scan's windows scanned whole, in the order they were scanned
// (their spools' own END, stream.js SD.wholes) -> [[name, task id,
// boot]], a name's last task (this run's first: task ids start at 1 each
// time Sancho starts, so only one run's ids compare)
// (the engine's qx_queue.c "winFiles": each name's last, by rank)
async function winFiles(s) {
  const wholes = await SD.wholes(s).catch(() => []);
  return onNow(
    "winFiles",
    () => JSON.stringify({ wholes, boot: lastQ.boot }),
    (r) => r.map((i) => wholes[i].slice()),
  );
}
