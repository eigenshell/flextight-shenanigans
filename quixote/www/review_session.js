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
async function claimToStartAScan() {
  if (ctl()) return true;
  if ((await claim(0)) !== true) return false;
  booted = null;
  watchQ();
  return true;
}
async function openTheScanAgainInControl() {
  try {
    if (!(await claimToStartAScan())) return st(NO_CONTROL, 1);
    await route();
  } catch (e) {
    st(plainAfterLog("session", e, SCANNER_NOT_ASKED), 1);
  }
}
const SCANNER_NOT_ASKED = "the scan server did not answer: try again";
const hasUnfinishedScanWork = () =>
  !!writersByWindowTask.size || [...workUnderWay.values()].some(({ said }) => said !== DEVELOPING);
let unfinishedWorkTold = { token: "", isUnfinished: false },
  unfinishedWorkTelling = null,
  unansweredTellingsInARow = 0;
function unfinishedWorkTell() {
  if (unfinishedWorkTelling) return;
  const token = sessionToken,
    isUnfinished = hasUnfinishedScanWork(),
    isTold = unfinishedWorkTold.token === token && unfinishedWorkTold.isUnfinished;
  if (!token || isUnfinished === isTold) return;
  let isAnswered = false,
    isRefused = false;
  unfinishedWorkTelling = fetch("/api/session?unfinished=" + (isUnfinished ? 1 : 0), { method: "PUT", headers: H() })
    .then((response) => {
      isAnswered = response.ok;
      isRefused = response.status >= 400 && response.status < 500;
      if (isAnswered) unfinishedWorkTold = { token, isUnfinished };
    })
    .catch(() => {})
    .finally(() => {
      unfinishedWorkTelling = null;
      if (isAnswered || isRefused) unansweredTellingsInARow = 0;
      if (isAnswered) unfinishedWorkTell();
      else if (!isRefused) retryPause(unansweredTellingsInARow++).p.then(unfinishedWorkTell);
    });
}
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
      st("another device took over the scanner: this page only watches (Confirm takes it back once it is free)", 1),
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
  const readOrNull = await scanRead(newest).catch(() => null);
  if (cur !== opened || ctl()) return;
  cur = newest;
  recordWatchedOrNull = readOrNull && readOrNull.scan;
  crumbShow(newest);
  const t = $("jobs");
  t.innerHTML = "<tr><th>Task</th><th>Frames</th><th>State</th></tr>";
  stripTasksById.clear();
  task = null;
  for (const x of q.tasks) {
    if (x.strip !== cur) continue;
    const r = t.insertRow();
    r.insertCell().textContent = x.kind;
    r.insertCell().textContent = x.frames.map(frameLabel).join(", ");
    r.insertCell().innerHTML = tag(
      x.state,
      x.state + (x.reason ? ": " + x.reason : ""),
    );
    const j = Object.assign({ op: x.kind }, x);
    stripTasksById.set(x.id, j);
    if (/running|waiting/.test(x.state)) task = j;
  }
  $("stop").disabled = true;
  $("ok").disabled = false;
  addButtonShow();
}
