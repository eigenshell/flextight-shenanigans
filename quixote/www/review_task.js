// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

function pull(j) {
  if (j.td || j.closed || !ctl()) return j.td;
  const s = cur,
    keep = j.kind === "preview";
  j.td = SD.open({ strip: s, name: j.name, id: j.id, boot: lastQ.boot || 0, live: 1, keep });
  if (j.kind === "preview") pvFollow(j.td);
  else if (WINDOW_TASK_NAME.test(j.name)) {
    const td = j.td;
    edgeFollow(j, td);
    afterFollow(j, td);
    if (j.kind === "share") wrFollow(s, j.name, j.id, j.frames, td);
  }
  else if (!keep) j.td.done.then(() => SD.drop(j.td));
  return j.td;
}
function follow(j) {
  if (task !== j) {
    $("log").textContent = "";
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
  $("again").hidden = true;
}
function onLine(t, id) {
  const j = stripTasksById.get(id),
    mine = !!j && task === j;
  if (mine) {
    const lg = $("log");
    lg.textContent += t + "\n";
    if (lg.textContent.length > 2e4)
      lg.textContent = lg.textContent.slice(-15e3);
  }
  const w = t.split(" ");
  if (w[0] !== "progress") return;
  if (w[1] === "file") return;
  if (!j || cur !== j.strip && j.strip !== undefined) return;
  if (w[1] === "calibration") {
    const [k, n] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / n) * 100).toFixed(1) + "%";
    st(what(j) + " · calibrating · line " + k + "/" + n);
  } else if (w[1] === "lines") {
    const [k, linesWithTheBarcodeLead] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / linesWithTheBarcodeLead) * 100).toFixed(1) + "%";
    st(what(j) + " · line " + k + "/" + linesWithTheBarcodeLead);
    const headerGaveTheImageLines = !!(streamedPreview.p && streamedPreview.p.lines);
    if (j.kind === "preview" && ctl() && !headerGaveTheImageLines) liveSize(linesWithTheBarcodeLead);
  } else if (w[1] === "focus") {
    const o = offsetsOf(j)[+w[2] - 1];
    st(
      what(j) +
        " · focusing · crop " +
        w[2] +
        (o === undefined ? "" : " at " + (o > 0 ? "+" : "") + o),
    );
  }
}
const whyTheServerFailed = (j) => (j.srv === "failed" ? j.reason || "failed" : "");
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
async function done(j) {
  const s = cur,
    mine = task === j;
  if (mine) busy(false);
  if (j.srv === "done") $("pb").style.width = "100%";
  if (mine && j.srv === "failed")
    st(what(j) + ": " + whyTheServerFailed(j) + "; see the log", 1);
  else if (mine && j.srv === "done" && j.kind !== "preview")
    st(what(j) + ": scanned");
  endTheDataStreamAsTheServerEndedItsTask(j);
  if (j.td && j.kind !== "preview" && j.srv === "done") await j.td.done;
  const wk = wrKey(j.name, lastQ.boot, j.id);
  if (writerFinishedByKey.has(wk)) await writerFinishedByKey.get(wk);
  if (j.td && j.kind !== "preview" && j.srv !== "done" && !keepSpoolsForTests)
    SD.remove(s, j.name);
  if (s !== cur) return;
  if (j.srv === "done" && WINDOW_TASK_NAME.test(j.name)) windowsScannedWhole.add(j.name);
  if (j.kind === "preview") {
    await previewDone(j.srv === "done", j);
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
