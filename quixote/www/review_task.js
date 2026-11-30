// SPDX-License-Identifier: GPL-2.0-or-later
// A task the box works on: its data pulled, its log and progress, its end.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// a task of this strip the box works on (or ended, still holding it):
// its data pulled into this browser (stream.js), acked there; the box
// keeps none. The preview feeds the live bar and the stream; a window
// feeds its frames' files (wrFollow)
function pull(j) {
  // a task closed here is handled (a preview pulled again would replay
  // its records into the stream: its frames detected twice)
  if (j.td || j.closed || !ctl()) return j.td;
  const s = cur,
    // a window's lines go to the writer from the spool, not kept (rule 6)
    keep = j.kind === "preview";
  j.td = SD.open({ strip: s, name: j.name, id: j.id, boot: lastQ.boot || 0, live: 1, keep });
  if (j.kind === "preview") pvFollow(j.td);
  else if (WIN.test(j.name)) {
    const td = j.td;
    edgeFollow(j, td);
    afterFollow(j, td);
    // its frames' files, written as the lines come (a stream lost:
    // they fail, said there)
    if (j.kind === "share") wrFollow(s, j.name, j.id, j.frames, td);
  }
  else if (!keep) j.td.done.then(() => SD.drop(j.td));
  return j.td;
}
// a task the box works on now: its log, its frames scanning, Stop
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
      j.frames.filter((n) => !landed.includes(n) || rescan.has(n)),
    );
    drawMarks();
  }
}
function busy(b) {
  $("stop").disabled = !b;
  $("again").hidden = true;
}
function onLine(t, id) {
  const j = tk.get(id),
    mine = !!j && task === j;
  if (mine) {
    const lg = $("log");
    lg.textContent += t + "\n";
    if (lg.textContent.length > 2e4)
      lg.textContent = lg.textContent.slice(-15e3);
  }
  const w = t.split(" ");
  if (w[0] !== "progress") return;
  // a window's files are the page's (pull)
  if (w[1] === "file") return;
  if (!j || cur !== j.strip && j.strip !== undefined) return;
  if (w[1] === "calibration") {
    // the 200 + 50 calibration lines: no image yet, no live bar
    const [k, n] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / n) * 100).toFixed(1) + "%";
    st(what(j) + " · calibrating · line " + k + "/" + n);
  } else if (w[1] === "lines") {
    const [k, n] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / n) * 100).toFixed(1) + "%";
    st(what(j) + " · line " + k + "/" + n);
    // the box's n counts the holder barcode's lead: only until the
    // header's lines (the image's) came
    if (j.kind === "preview" && ctl() && !(sv.p && sv.p.lines)) liveSize(n);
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
// a task's end, once its window's writer is through: its frames not
// written are to retry. A preview: its streamed frames sealed (else the
// scan from its spool); the scan's job, if held back while the preview ran,
// written now
async function done(j) {
  const s = cur,
    mine = task === j;
  if (mine) busy(false);
  if (j.srv === "done") $("pb").style.width = "100%";
  if (mine && j.srv === "failed")
    st(what(j) + ": " + (j.reason || "failed") + "; see the log", 1);
  else if (mine && j.srv === "done" && j.kind !== "preview")
    st(what(j) + ": scanned");
  // its data to its end first; a task that did not end done: its pull
  // let go (its file stays)
  if (j.td && j.kind !== "preview") {
    if (j.srv === "done") await j.td.done;
    else if (j.td.state !== "done") SD.drop(j.td);
  }
  // its writer through its frames (the folder may lag the scan: the
  // spool's backlog)
  const wk = wrKey(j.name, lastQ.boot, j.id);
  if (wrFin.has(wk)) await wrFin.get(wk);
  // a short scan: its frames aborted (wrFail), its spool gone (S4)
  if (j.td && j.kind !== "preview" && j.srv !== "done" && !spoolKeep)
    SD.remove(s, j.name);
  if (s !== cur) return;
  if (j.srv === "done" && WIN.test(j.name)) wins.add(j.name);
  if (j.kind === "preview") {
    await previewDone(j.srv === "done", j);
    maybeStart();
    return;
  }
  j.closed = 1;
  j.state = j.srv;
  for (const n of j.frames) {
    scanning.delete(n);
    if ((!landed.includes(n) || rescan.has(n)) && dec[n] === "confirmed")
      failed.add(n);
  }
  if (jobDirty) await putJob();
  drawMarks();
  jobs();
  // the job ended by a take-over (this page's): its frames not written
  // go on from here (the scan's record, plan decision U13)
  if (j.reason === "job ended") await recoverQueue(s);
  else maybeStart();
}
