// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let lastQ = { tasks: [] };
const eventSourceGaveUpReconnecting = (source) => source.readyState === EventSource.CLOSED;
// the strip whose review has reset the scan's state and handles its
// queue from here on (review: its snapshot replayed); until then a
// snapshot only becomes lastQ: a task pulled before the reset would be
// let go by it (its writer failed, stripTasksById cleared) and not pulled again
let reviewed = "";
const taskOf = (s, name) =>
  lastQ.tasks.find((x) => x.strip === s && x.name === name);
const sdOpen = (s, name) => {
  const t = taskOf(s, name);
  return { strip: s, name, id: t ? t.id : 0, boot: t ? lastQ.boot || 0 : 0, live: 1 };
};
const WINDOW_TASK_NAME = /^w(\d\d(?:\.\d\d)*)_h[0-9a-f]{8}(?:_g\d+)?$/,
  framesOf = (n) => n.match(WINDOW_TASK_NAME)[1].split(".").map(Number);
const clearQ = () =>
  (queueChangesInTurn = queueChangesInTurn
    .then(async () => {
      qTouch++;
      await api("/api/tasks?state=queued", { method: "DELETE" });
      for (const [id, j] of stripTasksById)
        if (j.state === "queued" && j.kind !== "preview") {
          for (const n of j.frames) if (dec[n] === "confirmed") framesToRetry.add(n);
          stripTasksById.delete(id);
        }
      jobs();
      drawMarks();
      st("queue cleared: its frames to retry (Confirm)");
    })
    .catch((e) => st(e.message, 1)));
const ended = (s) => /^(done|failed|stopped)$/.test(s);
const jobOf = (n) =>
  [...stripTasksById.values()].find(
    (j) => !j.closed && j.kind !== "preview" && j.frames.includes(n),
  );
const pvOpen = () =>
  [...stripTasksById.values()].find((j) => j.kind === "preview" && !j.closed);
const sweeping = () =>
  [...stripTasksById.values()].some(
    (j) => !j.closed && j.body && j.body.focus.sweep && !j.answered,
  );
let queueChangesInTurn = Promise.resolve(),
  boxActiveTaskIds = new Set();
let eventStreamFailuresInARow = 0;
const SANCHO_STREAM_OPENED_ASK_AGAIN = "sancho:open",
  SANCHO_PART_CHANGED_ASK_ITS_ROUTE = "sancho:changed",
  SANCHO_STATE_HANDLED = "sancho:state";
const sanchoSay = (type, detail) => dispatchEvent(new CustomEvent(type, { detail }));
function watchQ() {
  if (eventStream) eventStream.close();
  const me = (eventStream = new EventSource("/api/tasks/events" + (sessionToken ? "?token=" + sessionToken : "")));
  me.onopen = () => {
    eventStreamFailuresInARow = 0;
    sanchoSay(SANCHO_STREAM_OPENED_ASK_AGAIN);
  };
  me.addEventListener("queue", (e) => onQueue(JSON.parse(e.data)).then(() => sanchoSay(SANCHO_STATE_HANDLED)));
  me.addEventListener("session", (e) => {
    onSession(JSON.parse(e.data));
    sanchoSay(SANCHO_STATE_HANDLED);
  });
  me.addEventListener("changed", (e) => sanchoSay(SANCHO_PART_CHANGED_ASK_ITS_ROUTE, JSON.parse(e.data)));
  me.addEventListener("line", (e) => {
    const d = JSON.parse(e.data);
    onLine(d.text, d.id);
  });
  me.onerror = () => {
    if (eventSourceGaveUpReconnecting(me))
      retryPause(eventStreamFailuresInARow++).p.then(() => eventStream === me && watchQ());
  };
}
const warn = (q) =>
  ($("wn").textContent = [
    q.is_park_failed
      ? "the scanner could not park: no task starts until it does (the box tries again every 5 s)"
      : "",
  ]
    .filter((x) => x)
    .join(" · "));
function staleQ(q) {
  return q.boot === lastQ.boot && q.rev < lastQ.rev;
}
const qStep = (q, now) =>
  JSON.stringify({
    q,
    last: { boot: lastQ.boot, rev: lastQ.rev },
    live: [...boxActiveTaskIds],
    strip: cur,
    review: location.hash.slice(1, 3) === "s=",
    control: ctl(),
    reviewed,
    full: queueFull,
    preview_live: !!streamedPreview.live,
    took_over: [...tasksEndedByOurTakeOver],
    landed: framesWithDngInLibrary,
    dec,
    tasks: [...stripTasksById.values()].map((j) => ({
      id: j.id,
      kind: j.kind,
      state: j.state,
      closed: !!j.closed,
      ending: !!j.ending,
      wait: j.wait ? (j.wait[0] === undefined ? [] : [j.wait[0]]) : null,
      body: !!j.body,
    })),
    kept: q.tasks.map((x) => (x.strip === cur ? kept(x.name) : null)),
    now,
  });
const unsetWhatJsonLeftOut = (o, keyPaths) => {
  for (const p of keyPaths) p.slice(0, -1).reduce((t, k) => t[k], o)[p[p.length - 1]] = undefined;
};
function qApply(q, acts) {
  for (const [a, x, p, u] of acts) {
    const j = stripTasksById.get(x);
    switch (a) {
      case "newRun": newRun(); break;
      case "seen": boxActiveTaskIds = new Set(x); lastQ = q; break;
      case "warn": warn(q); break;
      case "viewer": staleDrawingBits &= ~STALE_JOBS; return viewerQ(q);
      case "new": unsetWhatJsonLeftOut(x, p); stripTasksById.set(x.id, x); break;
      case "fail": framesToRetry.add(x); break;
      case "set": Object.assign(j, p); unsetWhatJsonLeftOut(j, u); break;
      case "keep": keep(j); break;
      case "pull": pull(j); break;
      case "follow": follow(j); break;
      case "answer": answer(j); break;
      case "done": done(j); break;
      case "drop": stripTasksById.delete(x); break;
      case "show": jobs(); drawMarks(); break;
      case "start": queueFull = 0; maybeStart(); break;
    }
  }
}
const onQueue = (q) =>
  (queueChangesInTurn = queueChangesInTurn
    .then(() => {
      const now = Date.now();
      return queueCallUntilInputHolds("step", () => qStep(q, now), (r) => qApply(q, r.do));
    })
    .catch((e) => st(e.message, 1)));
function newRun() {
  for (const j of stripTasksById.values()) if (j.td && j.td.state !== "done") SD.drop(j.td);
  stripTasksById.clear();
  boxActiveTaskIds = new Set();
}
const what = (j) =>
  j.kind === "preview"
    ? "preview"
    : "frame" + (j.frames.length > 1 ? "s " : " ") + j.frames.join(", ");
