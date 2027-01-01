// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let lastQ = { tasks: [] };
const eventSourceGaveUpReconnecting = (source) => source.readyState === EventSource.CLOSED;
function queueIsSeen(q) {
  lastQ = q;
  scannerLinesOfListedTasksWrite();
}
let stripWhoseReviewHandlesItsQueue = "",
  queueTheScanOpenedWithOrNull = null;
const stripWhoseQueueAStepHandles = () => (queueTheScanOpenedWithOrNull ? "" : stripWhoseReviewHandlesItsQueue);
const taskOf = (s, name) =>
  lastQ.tasks.find((x) => x.strip === s && x.name === name);
const sdOpen = (s, name) => {
  const t = taskOf(s, name);
  return { strip: s, name, id: t ? t.id : 0, boot: t ? lastQ.boot || 0 : 0, live: 1 };
};
const windowFrames = async (name) => (await ft("window", "frames", JSON.stringify({ name }))).frames;
const queuedScans = () => [...stripTasksById.values()].filter((j) => j.state === "queued" && j.kind !== "preview");
function clearQ() {
  const named = (queued) => ({ task: queued.map((j) => j.id), frames: queued.flatMap((j) => j.frames) }),
    clearing = actionTaken("queue.cleared", named(queuedScans())),
    namedNow = () => clearing.isOfTheOpenScan() && named(queuedScans());
  return (queueChangesInTurn = queueChangesInTurn
    .then(async () => {
      qTouch++;
      const { boot } = lastQ;
      const { dropped } = await api("/api/tasks?state=queued", { method: "DELETE" });
      queuedTasksCleared(boot);
      if (dropped) clearing.done(namedNow());
      else clearing.notDone(namedNow());
      for (const j of queuedScans()) {
        leaveToRetry(j.frames, "cleared from the queue");
        stripTasksById.delete(j.id);
      }
      jobs();
      drawMarks();
      st("queue cleared: its frames to retry (Confirm)");
    })
    .catch((e) => {
      clearing.notDone({ ...namedNow(), refused: e.message });
      st(e.message, 1);
    }));
}
const ended = (s) => /^(done|failed|stopped)$/.test(s);
const jobOf = (n) =>
  [...stripTasksById.values()].find(
    (j) => !j.closed && j.kind !== "preview" && j.frames.includes(n),
  );
const pvOpen = () =>
  [...stripTasksById.values()].find((j) => j.kind === "preview" && !j.closed);
const probing = () =>
  [...stripTasksById.values()].some(
    (j) => !j.closed && j.body && j.body.focus.sweep && !j.answered,
  );
let queueChangesInTurn = Promise.resolve(),
  boxActiveTaskIds = new Set();
async function queueSettledFor(n) {
  while (qStale()) await qSync();
  if (queueTable.state[n] !== "confirmed") return;
  await queueChangesInTurn;
  while (qStale()) await qSync();
}
async function confirmedFramesQueued(numbers, action) {
  await orNotDone(action, QUEUE_NOT_READ, async () => {
    await decisionQueue;
    for (const n of numbers) await queueSettledFor(n);
  });
  return action.isOfTheOpenScan();
}
let eventStreamFailuresInARow = 0;
const SANCHO_STREAM_OPENED_ASK_AGAIN = "scanner:open",
  SANCHO_PART_CHANGED_ASK_ITS_ROUTE = "scanner:changed",
  SANCHO_STATE_HANDLED = "scanner:state";
const sanchoSay = (type, detail) => dispatchEvent(new CustomEvent(type, { detail }));
function watchQ() {
  if (eventStream) eventStream.close();
  const me = (eventStream = new EventSource("/api/tasks/events" + (sessionToken ? "?token=" + sessionToken : "")));
  let hasOpenedBefore = false;
  me.onopen = () => {
    eventStreamFailuresInARow = 0;
    scannerStreamOpened();
    if (hasOpenedBefore) scannerStreamAskItsBoot(me);
    hasOpenedBefore = true;
    sanchoSay(SANCHO_STREAM_OPENED_ASK_AGAIN);
  };
  me.addEventListener("queue", (e) => {
    const q = JSON.parse(e.data);
    scannerStreamSaysItsBoot(q.boot);
    onQueue(q).then(() => sanchoSay(SANCHO_STATE_HANDLED));
  });
  me.addEventListener("session", (e) => {
    const session = JSON.parse(e.data);
    scannerStreamSaysItsBoot(session.boot);
    onSession(session);
    sanchoSay(SANCHO_STATE_HANDLED);
  });
  me.addEventListener("changed", (e) => sanchoSay(SANCHO_PART_CHANGED_ASK_ITS_ROUTE, JSON.parse(e.data)));
  me.addEventListener("line", (e) => {
    const d = JSON.parse(e.data);
    onLine(d.text, d.id);
  });
  me.onerror = () => {
    addButtonShow();
    if (eventSourceGaveUpReconnecting(me))
      retryPause(eventStreamFailuresInARow++).p.then(() => eventStream === me && watchQ());
  };
}
const warn = (q) =>
  ($("wn").textContent = [
    q.is_park_failed
      ? "the scanner could not park: no scan starts until it does"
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
    reviewed: stripWhoseQueueAStepHandles(),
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
      case "seen":
        boxActiveTaskIds = new Set(x);
        queueIsSeen(q);
        if (!q.isSeenAlready) taskStatesSay(q);
        receiveEveryScanTheOpeningPageCannotFollowYet(q);
        break;
      case "warn": warn(q); break;
      case "viewer": staleDrawingBits &= ~STALE_JOBS; return viewerQ(q);
      case "new": unsetWhatJsonLeftOut(x, p); stripTasksById.set(x.id, x); break;
      case "fail": framesToRetry.add(x); break;
      case "set": Object.assign(j, p); unsetWhatJsonLeftOut(j, u); break;
      case "keep": keep(j); break;
      case "pull": pull(j); break;
      case "follow": follow(j); break;
      case "answer": answer(j); break;
      case "done": untilDone(done(j), j.kind === "preview" ? SCAN_IS_ABOUT_TO_START : SAVING); break;
      case "drop": taskGoneSay(q.boot, j, "dropped"); stripTasksById.delete(x); break;
      case "show": jobs(); drawMarks(); break;
      case "start": queueFull = 0; maybeStart(); break;
    }
  }
  focusCropsScoredBeforeAReloadKeep();
  addButtonShow();
  const id = scanNotToLeave(),
    isOnTheScreen = id === cur && location.hash.startsWith("#s=");
  if (id && hasAScreenOpened && !isOnTheScreen) isSentBackToTheScanNotToLeave();
}
const hasAScanFinishedSince = (before, now, s) =>
  before.boot === now.boot &&
  before.tasks.some((x) => x.strip === s && !ended(x.state) &&
    now.tasks.some((y) => y.id === x.id && y.state === "done"));
function queueStep(q) {
  const now = Date.now();
  return queueCallUntilInputHolds("step", () => qStep(q, now), (r) => qApply(q, r.do));
}
async function queueFollow(q) {
  const before = queueTheScanOpenedWithOrNull,
    newest = staleQ(q) ? lastQ : q;
  queueTheScanOpenedWithOrNull = null;
  if (!before || stripWhoseReviewHandlesItsQueue !== cur || !hasAScanFinishedSince(before, newest, cur)) return queueStep(q);
  lastQ = before;
  await queueStep({ ...before, isSeenAlready: true });
  return queueStep(newest);
}
const onQueue = (q) => {
  queueHeard(q);
  return (queueChangesInTurn = queueChangesInTurn
    .then(() => queueFollow(q))
    .catch((e) => st(textForUser(e, "the scan queue could not be followed: reload the page"), 1)));
};
function newRun() {
  for (const j of stripTasksById.values()) if (j.td && j.td.state !== "done") SD.drop(j.td);
  stripTasksById.clear();
  boxActiveTaskIds = new Set();
}
const what = (j) =>
  j.kind === "preview"
    ? "preview"
    : "frame" + (j.frames.length > 1 ? "s " : " ") + j.frames.map(frameLabel).join(", ");
