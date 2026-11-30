// SPDX-License-Identifier: GPL-2.0-or-later
// A task's data stream retrying, said with a Cancel; its spool held by
// another tab, said.
// A part of the review screen: review.js lists the parts.
"use strict";

// a task's data stream retrying (stream.js): said with a Cancel. Cancel
// stops the task as Stop does while the box still has it queued, running
// or waiting, and says so. Every retry failing stops nothing: the box
// keeps the task and this browser its spool, so a reload goes on per
// record (spec rule 6, S1); with no reader for 11 min the box fails the
// task itself (SC_DATA_READER_TIMEOUT_MS) and done() takes it from there.
// stream.js says when a retry starts and ends (SD.onretry); dsTick only
// counts its seconds down on screen while one waits (clock.js; its
// cancel, null when none)
let dsTick = null;
const dsTask = (td) => [...tk.values()].find((j) => j.td === td) || null;
function dsShow() {
  const j = [...tk.values()].find((x) => x.td && x.td.retry),
    el = $("dsr"),
    b = $("dsc");
  if (!j || !el) {
    if (dsTick) dsTick();
    dsTick = null;
    if (el) el.hidden = b.hidden = true;
    return;
  }
  const r = j.td.retry,
    left = Math.max(0, Math.ceil((r.at + r.ms - Date.now()) / 1000));
  el.textContent =
    what(j) + ": data stream lost: retry " + r.n + "/" + r.of +
    (left ? " in " + left + " s" : " now");
  el.hidden = b.hidden = false;
  b.onclick = () => SD.cancel(j.td);
  if (!dsTick) dsTick = clockEvery(1000, dsShow);
}
SD.onretry = async (td) => {
  dsShow();
  if (!td.out && !td.cancelled) return;
  const j = dsTask(td);
  if (!j) return;
  const why = td.cancelled ? "data stream cancelled" : td.why;
  if (!/^(queued|running|waiting)$/.test(j.srv)) return st(what(j) + ": " + why, 1);
  if (!td.cancelled)
    return st(what(j) + ": " + why + ": the box keeps the task: reload to go on", 1);
  try {
    await api("/api/tasks/" + j.id, { method: "DELETE" });
    st(what(j) + ": " + why + ": the task is stopped", 1);
  } catch (e) {
    st(what(j) + ": " + why + "; stopping it failed: " + e.message, 1);
  }
};
// a task's spool owned by another tab of this browser (stream.js): its
// data waits until that tab lets go (closed, or its run over), said
SD.onheld = (td) => {
  const j = dsTask(td);
  st((j ? what(j) + ": " : "") + "its scan data is open in another tab of this browser: " +
     "this tab goes on once that one is closed", 1);
};
