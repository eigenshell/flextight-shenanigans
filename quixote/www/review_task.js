// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

function pull(j) {
  if (j.td || j.closed || !ctl()) return j.td;
  const s = cur,
    keep = j.kind === "preview";
  j.td = SD.open({ strip: s, name: j.name, id: j.id, boot: lastQ.boot || 0, live: 1, keep });
  if (j.kind === "preview") pvFollow(j.td);
  else if (j.window) {
    const td = j.td,
      checks = windowChecks(j);
    edgeFollow(j, td, checks);
    afterFollow(j, td, checks);
    if (j.body && j.body.single_pass) filmShiftFollow(j, td);
    focusCropsReceivedSay(s, j, td);
    if (j.kind === "scan") wrFollow(s, j.name, j.id, j.frames, td);
  }
  else if (!keep) j.td.done.then(() => SD.drop(j.td));
  return j.td;
}
const windowChecks = (j) =>
  ft("window", "follow", JSON.stringify({
    task: { name: j.name, kind: j.kind, srv: j.srv, bucket: j.bucket, body: j.body, src: j.src },
  })).catch(() => ({ edge: null, probe_band: null }));
function follow(j) {
  if (task !== j) {
    task = j;
    fzReset();
    $("pb").style.width = "0";
  }
  busy(true);
  if (j.kind !== "preview") {
    scanning = new Set(
      j.frames.filter((n) => !framesWithDngInLibrary.includes(n) || rescan.has(n)),
    );
    drawMarks();
  }
}
function busy(b) {
  $("stop").disabled = !b;
}
function onLine(t, id) {
  const j = stripTasksById.get(id);
  logSay(id ? "scanner[" + id + "]" : "scanner", t, NO_SCAN_LOG);
  scanLogScannerLine(t, id);
  const w = t.split(" ");
  if (w[0] !== "progress") return;
  if (!j || cur !== j.strip && j.strip !== undefined) return;
  if (w[1] === "calibration") {
    const [k, n] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / n) * 100).toFixed(1) + "%";
    st(what(j) + " · calibrating");
  } else if (w[1] === "lines") {
    const [k, linesWithTheBarcodeLead] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / linesWithTheBarcodeLead) * 100).toFixed(1) + "%";
    st(what(j) + " · " + Math.floor((100 * k) / linesWithTheBarcodeLead) + " %");
    const headerGaveTheImageLines = !!(streamedPreview.p && streamedPreview.p.lines);
    if (j.kind === "preview" && ctl() && !headerGaveTheImageLines) liveSize(linesWithTheBarcodeLead);
  } else if (w[1] === "focus") {
    st(what(j) + " · finding focus");
  }
}
const whyTheServerFailed = (j) => (j.srv === "failed" ? j.reason || "failed" : ""),
  HOLDER_REFUSALS_SAID_ALONE = [
    "unrecognized holder",
    "invalid holder definition",
  ],
  failureSaid = (j) => {
    const why = whyTheServerFailed(j);
    return HOLDER_REFUSALS_SAID_ALONE.includes(why) ? why : what(j) + ": " + why;
  };
function endTheDataStreamAsTheServerEndedItsTask(j) {
  const td = j.td,
    why = whyTheServerFailed(j);
  if (!td) return;
  if (j.kind === "preview") {
    if (why) SD.stop(td, why);
    else SD.pullTheRestNow(td);
  } else if (j.srv === "done") SD.pullTheRestNow(td);
  else if (td.state === "done") return;
  else if (why) SD.endOnItsOwnSocketsLastWord(td, why);
  else SD.drop(td, "closed");
}
async function endATaskTheServerHasDropped(j) {
  if (!j || j.closed || j.ending) return;
  j.ending = 1;
  if (j.td) SD.pullTheRestNow(j.td);
  const isWhole = !!j.td && (await j.td.done);
  if (stripTasksById.get(j.id) !== j) return;
  j.srv = isWhole ? "done" : "stopped";
  taskStateSay(lastQ.boot, j, j.srv);
  await done(j);
}
async function done(j) {
  const s = cur,
    mine = task === j;
  if (mine) busy(false);
  if (j.srv === "done") $("pb").style.width = "100%";
  if (mine && j.srv === "failed")
    st(failureSaid(j), 1);
  else if (mine && j.srv === "done" && j.kind !== "preview")
    st(what(j) + ": scanned");
  endTheDataStreamAsTheServerEndedItsTask(j);
  if (j.td && j.kind !== "preview" && j.srv === "done") await j.td.done;
  const wk = wrKey(j.name, lastQ.boot, j.id);
  if (writerFinishedByKey.has(wk)) await writerFinishedByKey.get(wk);
  if (j.td && j.kind !== "preview" && j.srv !== "done" && !keepSpoolsForTests)
    SD.remove(s, j.name);
  const isWholeWindow = j.srv === "done" && (await windowFrames(j.name)) !== null;
  if (s !== cur) return;
  if (isWholeWindow) windowsScannedWhole.add(j.name);
  if (j.kind === "preview") {
    const key = endedWithNothingToSaveKey(lastQ.boot, j.id),
      hasNothingToSave = await previewDone(j.srv === "done", j);
    if (hasNothingToSave) ss(key, "1");
    maybeStart();
    return;
  }
  j.closed = 1;
  j.state = j.srv;
  for (const n of j.frames) {
    scanning.delete(n);
    if ((!framesWithDngInLibrary.includes(n) || rescan.has(n)) && dec[n] === "confirmed")
      framesToRetry.add(n);
  }
  if (jobWaitsForPreviewEnd) await putJob();
  drawMarks();
  jobs();
  const endedByThisPagesTakeOver = j.reason === "job ended";
  if (endedByThisPagesTakeOver) await recoverQueue(s);
  else maybeStart();
}
