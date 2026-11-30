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
  scanLanded();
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
  const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
  if (first) await pick(first.n);
  st("");
}
// S5: this scan's spools (stream.js) -> the names still here. Removed:
// those of ended tasks that are not a scanned window (ws) with a frame
// not written (the scan's record: landed); a task the box still works on keeps
// its own (followed from it); the preview's stays. Best effort
async function spoolSweep(s, ws) {
  const dir = await (
      await (await navigator.storage.getDirectory()).getDirectoryHandle("strips")
    ).getDirectoryHandle(encodeURIComponent(s)),
    have = new Set(),
    gone = new Set();
  for await (const f of dir.keys()) {
    const m = decodeURIComponent(f).match(SPOOL_NAME);
    if (!m || m[1] === "strip") continue;
    const t = +m[2] === lastQ.boot && lastQ.tasks.find((x) => x.id === +m[3]),
      w = ws.find(([n, id, b]) => n === m[1] && id === +m[3] && b === +m[2]);
    if ((t && !ended(t.state)) || (w && framesOf(m[1]).some((n) => !landed.includes(n))))
      have.add(m[1]);
    else gone.add(m[1]);
  }
  if (!spoolKeep) for (const n of gone) SD.remove(s, n);
  return have;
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
async function winFiles(s) {
  const at = {},
    rank = ([t, b]) => (b === lastQ.boot ? 2 ** 32 : 0) + t;
  for (const [n, t, b] of await SD.wholes(s).catch(() => []))
    if (WIN.test(n) && !(at[n] && rank(at[n]) > rank([t, b]))) at[n] = [t, b];
  return Object.keys(at)
    .sort((a, b) => rank(at[a]) - rank(at[b]))
    .map((n) => [n, at[n][0], at[n][1]]);
}
