// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function load() {
  const s = cur,
    opened = openScan;
  const storedPreview = await SD.whole(sdOpen(s, "strip"));
  if (s !== cur || !openScan) return;
  await scanLanded();
  if (s !== cur || !openScan) return;
  const detectedJob = openScan.detected,
    job = openScan.job;
  const p = storedPreview.p,
    raw = p && p.raw,
    cal = p && p.cal(),
    faul = p && p.faul,
    partHeader = p && p.head;
  if (!raw || !cal) {
    if (detectedJob && job && (await recover(s, job))) return;
    if (!pvOpen()) pvSay("the scan's preview is not in this browser");
    if (detectedJob) st("preview: " + storedPreview.m, 1);
    else if (!$("rst").classList.contains("err")) st("no preview yet");
    return;
  }
  meta = await partHeaderOrStandard(partHeader);
  await edits();
  if (s !== cur) return;
  const rawLineBytes = +(meta.match(/^px=(\d+)/m) || [0, 666])[1] * 6;
  try {
    const firstFrame = openScan.first_frame || (await libFirstFrame(cur));
    if (s !== cur) return;
    firstFrameOfThePreviewShown = firstFrame;
    await ft("streamBegin", cal, meta, faul, slideOf(), holderOf(), firstFrame);
    const a = await ft(
        "streamFeed",
        raw.subarray(0, raw.length - (raw.length % rawLineBytes)),
      ),
      b = await ft("streamEnd");
    streamedPreview.grid = a.grid || b.grid;
    pvOk = 1;
    pvSay();
  } catch (e) {
    const why = textForUser(e, "it could not be shown: " + pressToPreviewAgain());
    pvSay("the scan's preview: " + why);
    return st("preview: " + why, e);
  }
  frames = (await ft("jobJson", meta)).frames;
  await ownJob();
  if (s !== cur) return;
  frames = (await ft("jobJson", meta)).frames;
  pvImg = await bar(raw, cal);
  SD.drop(storedPreview.td);
  const ws = await winFiles(s);
  if (s !== cur) return;
  for (const [n] of ws) windowsScannedWhole.add(n);
  await finishTheCleanUpOfNamedDngs(s).catch(() => {});
  if (s !== cur) return;
  const have = await spoolSweep(s, ws, opened).catch(() => new Set());
  if (s !== cur) return;
  for (const [n, id, b] of ws) {
    const isLeftToTheQueue = SD.isReceivedBeforeThePageFollows(s, n);
    if (have.has(n) && !isLeftToTheQueue) await spoolWrite(s, n, id, b);
  }
  drawStrip();
  jobs();
  while (qStale()) await qSync();
  const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
  st("");
  if (first) await pick(first.n);
}
async function spoolSweep(s, ws, opened) {
  const isStillOpen = () => cur === s && openScanId === s && openScan === opened,
    isUnderWay = (name) => [...writersByWindowTask.values()].some((q) => q.s === s && q.name === name) ||
      [...stripTasksById.values()].some((j) => !j.closed && j.name === name);
  const spools = (await SD.list(s)).map(([name, id, boot]) => [name, id, boot]);
  const wholes = [];
  for (const whole of ws) if ((await framesOfACopy(s, ...whole)).some((f) => f.isNeeded)) wholes.push(whole);
  if (!isStillOpen()) return new Set();
  return queueCallUntilInputHolds(
    "spoolSweep",
    () =>
      JSON.stringify({
        spools,
        boot: lastQ.boot,
        tasks: lastQ.tasks.map((x) => [x.id, x.state]),
        wholes,
        landed: [],
      }),
    (r) => {
      if (!isStillOpen()) return new Set();
      const namesWithCropsToRead = new Set(focusCropsScored().filter((crop) => crop.scanId === s).map((crop) => crop.name));
      const mayRemove = isTaskListRead() && !keepSpoolsForTests;
      const isKept = (n) => namesWithCropsToRead.has(n) || isUnderWay(n) || r.have.includes(n);
      if (mayRemove) for (const n of r.gone) if (!isKept(n)) SD.remove(s, n);
      return new Set(r.have);
    },
  );
}
async function spoolWrite(s, name, id, boot) {
  const fr = (await framesOfACopy(s, name, id, boot)).filter((f) => f.maySave).map((f) => f.n);
  if (s !== cur) return;
  if (!fr.length) return void windowsScannedWhole.delete(name);
  const td = SD.open({ strip: s, name, id, boot, live: 1, keep: false });
  wrFollow(s, name, id, fr, td, boot);
  for (const crop of focusCropsTakenIntoCare(s, (c) => c.task === id && c.boot === boot)) focusCropFromItsStreamKeep(crop, td);
  const fin = writerFinishedByKey.get(wrKey(name, boot, id));
  if (fin)
    fin.then(() => {
      if (s !== cur) return;
      for (const n of fr) if (!framesWithDngInLibrary.includes(n) && dec[n] === "confirmed") framesToRetry.add(n);
      drawMarks();
      jobs();
    });
}
async function copiesTheServerCanComplete(s) {
  const copies = [];
  for (const [name, id, boot] of await SD.list(s)) {
    const isListed = boot === lastQ.boot && lastQ.tasks.some((x) => x.id === id && !/^(failed|stopped)$/.test(x.state)),
      isNoted = ((await windowFrames(name)) || []).some((n) => copyNoteOrNull(s, n, taskKey(boot, id)));
    if (isListed && isNoted) copies.push([name, id, boot]);
  }
  return copies;
}
async function winFiles(s) {
  const wholes = [...(await SD.wholes(s).catch(() => [])), ...(await copiesTheServerCanComplete(s))];
  return queueCallUntilInputHolds(
    "winFiles",
    () => JSON.stringify({ wholes, boot: lastQ.boot }),
    (r) => r.map((i) => wholes[i].slice()),
  );
}
