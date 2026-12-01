// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let stopRetryCountdown = null;
const dsTask = (td) => [...stripTasksById.values()].find((j) => j.td === td) || null;
function dsShow() {
  const j = [...stripTasksById.values()].find((x) => x.td && x.td.retry),
    el = $("dsr"),
    b = $("dsc");
  if (!j || !el) {
    if (stopRetryCountdown) stopRetryCountdown();
    stopRetryCountdown = null;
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
  if (!stopRetryCountdown) stopRetryCountdown = clockEvery(1000, dsShow);
}
SD.onRetryStateChange = async (td) => {
  dsShow();
  if (!td.retriesExhausted && !td.cancelled) return;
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
SD.onSpoolHeldByOtherTab = (td) => {
  const j = dsTask(td);
  st((j ? what(j) + ": " : "") + "its scan data is open in another tab of this browser: " +
     "this tab goes on once that one is closed", 1);
};
