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
    what(j) + ": lost touch with the scanner: trying again" + (left ? " in " + left + " s" : " now");
  el.hidden = b.hidden = false;
  b.onclick = () => {
    const cancelling = actionTaken("retry.cancelled", { task: j.id, frames: j.frames });
    SD.cancel(j.td);
    cancelling.done();
  };
  if (!stopRetryCountdown) stopRetryCountdown = clockEvery(1000, dsShow);
}
SD.onRetryStateChange = async (td) => {
  dsShow();
  if (!td.retriesExhausted && !td.cancelled) return;
  const j = dsTask(td);
  if (!j) return;
  const why = td.cancelled ? "cancelled" : td.why;
  if (!/^(queued|running|waiting)$/.test(j.srv)) return st(what(j) + ": " + why, 1);
  if (!td.cancelled)
    return st(what(j) + ": " + why + ": the scanner keeps the task: reload to go on", 1);
  try {
    await api("/api/tasks/" + j.id, { method: "DELETE" });
    st(what(j) + ": " + why + ": the task is stopped", 1);
  } catch (e) {
    st(what(j) + ": " + why + "; stopping it failed: " + e.message, 1);
  }
};
const A_TASKS_END_REACHES_THE_PAGE_WITHIN_MS = 30000;
const streamsTaskInTheLastSnapshot = (o) =>
  (lastQ.boot || 0) === o.boot && lastQ.tasks.find((x) => x.id === o.id);
SD.whyTheServerFailedTask = (o) => {
  const t = streamsTaskInTheLastSnapshot(o);
  return t && t.state === "failed" ? t.reason || "failed" : "";
};
const reconnectTheEventStreamWaitingOutItsBackoffNowTheBoxAnswered = () => {
  if (eventStream && eventSourceGaveUpReconnecting(eventStream)) watchQ();
};
SD.whenTheServerSaysTheTaskEnded = (o) =>
  new Promise((y) => {
    const said = () => {
      const t = streamsTaskInTheLastSnapshot(o);
      return !t || ended(t.state);
    };
    if (said()) return y();
    reconnectTheEventStreamWaitingOutItsBackoffNowTheBoxAnswered();
    let stopWaiting = null;
    const over = () => {
        removeEventListener(SANCHO_STATE_HANDLED, check);
        stopWaiting();
        y();
      },
      check = () => {
        if (said()) over();
      };
    addEventListener(SANCHO_STATE_HANDLED, check);
    stopWaiting = clockAfter(A_TASKS_END_REACHES_THE_PAGE_WITHIN_MS, over);
  });
SD.onSpoolHeldByOtherTab = (td) => {
  const j = dsTask(td);
  st((j ? what(j) + ": " : "") + "its scan data is open in another tab of this browser: " +
     "this tab goes on once that one is closed", 1);
};
