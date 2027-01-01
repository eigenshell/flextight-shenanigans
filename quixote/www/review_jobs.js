// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let jobRows = new Map();
const tag = (stateClass, text) =>
  '<i class="tag ' +
  stateClass +
  '">' +
  text.replace(/&/g, "&amp;").replace(/</g, "&lt;") +
  "</i>";
function jobs() {
  qLate(STALE_JOBS);
  const t = $("jobs"),
    ns = frames.map((f) => f.n + " " + frameLabel(f.n)).join();
  if (t.dataset.ns !== ns || !t.rows.length) {
    t.innerHTML = "<tr><th>Frame</th><th>Name</th><th>State</th></tr>";
    jobRows = new Map();
    for (const f of frames) {
      const r = t.insertRow();
      r.insertCell().textContent = frameLabel(f.n);
      r.insertCell();
      r.insertCell();
      jobRows.set(f.n, r);
    }
    t.dataset.ns = ns;
  }
  for (const f of frames) {
    const r = jobRows.get(f.n),
      name = nm[f.n] || autoName(f.n),
      s = stateOf(f);
    if (r.cells[1].textContent !== name) r.cells[1].textContent = name;
    const kind = queueTable.button[f.n] || "",
      shown = s + " " + kind;
    if (s !== undefined && r.dataset.shown !== shown) {
      r.cells[2].innerHTML = tag(s, s);
      if (kind) r.cells[2].append(scanAgainButton(f.n, kind));
      r.dataset.shown = shown;
    }
  }
  showJobLeft();
  retryButtonsShow();
  wakeHold();
}
function showJobLeft() {
  $("jobLeft").textContent = queueTable.job_left;
  $("clr").hidden = !queueTable.clear;
}
