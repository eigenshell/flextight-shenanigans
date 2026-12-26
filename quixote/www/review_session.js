// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const tasksEndedByOurTakeOver = new Set();
$("tko").onclick = async () => {
  const taking = actionTaken("control.taken"),
    isAgreed = confirm("Take over the scanner? The other device's job ends (its finished scans stay)."),
    answer = isAgreed ? "take over" : "cancel";
  if (!isAgreed) {
    taking.notDone({ answer });
    return;
  }
  const open = [...stripTasksById.values()].filter(
    (j) => !j.closed && !ended(j.srv || j.state),
  );
  const r = await claim(1);
  if (r !== true) {
    const refused = plainAfterLog("session", "take over refused: " + r, "could not take over: " + r);
    taking.notDone({ answer, refused });
    return st(refused, 1);
  }
  taking.done({ answer });
  for (const j of open) tasksEndedByOurTakeOver.add(j.id);
  booted = null;
  watchQ();
  route();
};
addEventListener("pagehide", () => {
  scanFlush();
  if (ctl())
    fetch("/api/session", {
      method: "DELETE",
      headers: H(),
      keepalive: true,
    });
});
function releaseSpoolHandlesForTheTabThatTookOver() {
  SD.dropWhatThePageNeverFollowed();
  for (const j of stripTasksById.values())
    if (j.td && j.td.state !== "done") {
      SD.drop(j.td);
      j.td = null;
    }
}
function onSession(x) {
  serverBootHeard(x.boot);
  if (!ctl() || x.epoch === epoch) return;
  reviewLog("control.lost", { from: epoch, to: x.epoch });
  sessionToken = "";
  scannerLinesLetGoAll();
  addButtonShow();
  ss("tok", "");
  releaseSpoolHandlesForTheTabThatTookOver();
  stopWritersKeepingTheBrowsersCopies("another device took over the scanner");
  if (typeof outSession === "function") outSession();
  $("vw").hidden = false;
  watchQ();
  if (cur && location.hash.slice(1, 3) === "s=")
    review(cur).then(() =>
      st("another device took over the scanner: this page only watches", 1),
    );
  else closeTheLastScanAfterItsPendingSave();
}
function viewer(q) {
  st("another device controls the scanner: watching (Take over to control it)");
  return onQueue(q);
}
async function crumbShow(id) {
  const said = await scanInWords(id);
  if (cur !== id || !location.hash.startsWith("#s=")) return;
  $("crumb").textContent = said;
}
async function viewerQ(q) {
  const opened = cur,
    newest = await libNewestAmong(opened, q.tasks.map((t) => t.strip));
  if (cur !== opened || ctl()) return;
  cur = newest;
  crumbShow(newest);
  const t = $("jobs");
  t.innerHTML = "<tr><th>Task</th><th>Frames</th><th>State</th></tr>";
  stripTasksById.clear();
  task = null;
  for (const x of q.tasks) {
    if (x.strip !== cur) continue;
    const r = t.insertRow();
    r.insertCell().textContent = x.kind;
    r.insertCell().textContent = x.frames.join(", ");
    r.insertCell().innerHTML = tag(
      x.state,
      x.state + (x.reason ? ": " + x.reason : ""),
    );
    const j = Object.assign({ op: x.kind }, x);
    stripTasksById.set(x.id, j);
    if (/running|waiting/.test(x.state)) task = j;
  }
  $("stop").disabled = true;
  addButtonShow();
}
