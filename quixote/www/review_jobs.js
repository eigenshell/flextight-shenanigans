// SPDX-License-Identifier: GPL-2.0-or-later
// The job list under the work area, and the frames still to come.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// the job list; confirmed frames go to the box's batch (a FIFO of jobs
// run one after the other) a moment after the last decision
// one row per frame, keyed by its number; a cell is set only when its
// text changed, the rows rebuilt only when the frame list did; names
// from the page's map (nm), no worker call
let jobRows = new Map();
// a state in its tag (class: the state; t: the text, escaped)
const tag = (c, t) =>
  '<i class="tag ' +
  c +
  '">' +
  t.replace(/&/g, "&amp;").replace(/</g, "&lt;") +
  "</i>";
function jobs() {
  const t = $("jobs"),
    ns = frames.map((f) => f.n).join();
  if (t.dataset.ns !== ns || !t.rows.length) {
    t.innerHTML = "<tr><th>Frame</th><th>Name</th><th>State</th></tr>";
    jobRows = new Map();
    for (const f of frames) {
      const r = t.insertRow();
      r.insertCell().textContent = f.n;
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
    if (r.cells[2].textContent !== s) r.cells[2].innerHTML = tag(s, s);
  }
  batInd();
  wakeHold();
}
// the queue, said: this strip's frames still to come; Clear (shown with
// a queued task) drops the queued tasks, box-wide, their frames to retry
function batInd() {
  const left = new Set();
  let q = 0;
  for (const j of tk.values())
    if (!j.closed && j.kind !== "preview") {
      if (j.state === "queued") q = 1;
      for (const n of j.frames)
        if (!landed.includes(n) || rescan.has(n)) left.add(n);
    }
  $("bat").textContent = left.size
    ? "Scanning · " +
      left.size +
      " frame" +
      (left.size > 1 ? "s" : "") +
      " left"
    : "";
  $("clr").hidden = !q;
}
