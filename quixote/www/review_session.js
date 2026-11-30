// SPDX-License-Identifier: GPL-2.0-or-later
// Who controls the scanner: take over, let go, watch.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// the tasks of the job this page's take-over ended: they stop on the
// box, so their data is not pulled (a writer for it would only fail
// when they do, and hold up the frames' new task) nor a sweep of theirs
// answered; their frames go on from the scan's record once they end
const tookOver = new Set();
$("tko").onclick = async () => {
  if (
    !confirm(
      "Take over the scanner? The other device's job ends (its finished scans stay).",
    )
  )
    return;
  const open = [...tk.values()].filter(
    (j) => !j.closed && !ended(j.srv || j.state),
  );
  const r = await claim(1);
  if (r !== true) return st("take over: " + r, 1);
  for (const j of open) tookOver.add(j.id);
  booted = null;
  watchQ();
  route();
};
// released when the page goes (refused while a job runs: a reload claims
// it again); the scan's pending save sent on its way first
addEventListener("pagehide", () => {
  scanFlush();
  if (ctl())
    fetch("/api/session", {
      method: "DELETE",
      headers: H(),
      keepalive: true,
    });
});
// another page took control: this one watches from now on
function onSession(x) {
  if (!ctl() || x.epoch === epoch) return;
  tok = "";
  ss("tok", "");
  // its pulls stop (it acks no more): the files stay, the controlling
  // page goes on from them (one sync handle a file: a second tab here
  // could not open them while this one holds them)
  for (const j of tk.values())
    if (j.td && j.td.state !== "done") {
      SD.drop(j.td);
      j.td = null;
    }
  if (typeof outSession === "function") outSession();   // rows and SCAN
  $("vw").hidden = false;
  watchQ();
  if (cur && location.hash.slice(1, 3) === "s=")
    review(cur).then(() =>
      st("another device took over the scanner: this page only watches", 1),
    );
}
// a viewer: the strip's tasks and their progress (from the stream's
// lines), never image data
function viewer(q) {
  st("another device controls the scanner: watching (Take over to control it)");
  return onQueue(q);
}
function viewerQ(q) {
  const t = $("jobs");
  t.innerHTML = "<tr><th>Task</th><th>Frames</th><th>State</th></tr>";
  tk.clear();
  task = null;
  for (const x of q.tasks) {
    if (x.strip !== cur) continue;
    const r = t.insertRow();
    r.insertCell().textContent = x.kind + " " + x.name;
    r.insertCell().textContent = x.frames.join(", ");
    r.insertCell().innerHTML = tag(
      x.state,
      x.state + (x.reason ? ": " + x.reason : ""),
    );
    const j = Object.assign({ op: x.kind }, x);
    tk.set(x.id, j);
    if (/running|waiting/.test(x.state)) task = j;
  }
  $("stop").disabled = true;
}
