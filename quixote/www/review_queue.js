// SPDX-License-Identifier: GPL-2.0-or-later
// The scanner's queue followed: its event stream, snapshots, this
// strip's tasks.
// A part of the review screen: review.js lists the parts.
"use strict";

// the box's last snapshot: a task still there by name goes on from the
// records this browser holds (stream.js)
let lastQ = { tasks: [] };
// the strip whose review has reset the scan's state and handles its
// queue from here on (review: its snapshot replayed); until then a
// snapshot only becomes lastQ: a task pulled before the reset would be
// let go by it (its writer failed, tk cleared) and not pulled again
let reviewed = "";
const taskOf = (s, name) =>
  lastQ.tasks.find((x) => x.strip === s && x.name === name);
const sdOpen = (s, name) => {
  const t = taskOf(s, name);
  return { strip: s, name, id: t ? t.id : 0, boot: t ? lastQ.boot || 0 : 0, live: 1 };
};
// a window task's name: its frames, then its window hashed (ft("tasks"));
// _g<k>: a rescan of the same window
const WIN = /^w(\d\d(?:\.\d\d)*)_h[0-9a-f]{8}(?:_g\d+)?$/,
  framesOf = (n) => n.match(WIN)[1].split(".").map(Number);
// through bq: no enqueue or unconfirm between the DELETE and the frames
// marked
const clearQ = () =>
  (bq = bq
    .then(async () => {
      qTouch++;
      await api("/api/tasks?state=queued", { method: "DELETE" });
      for (const [id, j] of tk)
        if (j.state === "queued" && j.kind !== "preview") {
          for (const n of j.frames) if (dec[n] === "confirmed") failed.add(n);
          tk.delete(id);
        }
      jobs();
      drawMarks();
      st("queue cleared: its frames to retry (Confirm)");
    })
    .catch((e) => st(e.message, 1)));
const ended = (s) => /^(done|failed|stopped)$/.test(s);
// the open window task a frame is in: queued, running, waiting, or ended
// with its end not handled here yet (its window's files being written)
const jobOf = (n) =>
  [...tk.values()].find(
    (j) => !j.closed && j.kind !== "preview" && j.frames.includes(n),
  );
// this strip's preview, while its lines are still coming (the page's
// view: until the last line of its data is fed, whatever the box
// says)
const pvOpen = () =>
  [...tk.values()].find((j) => j.kind === "preview" && !j.closed);
// a window task whose sweep waits for the page's answer (or is not
// answered yet): the windows after it wait for its offset
const sweeping = () =>
  [...tk.values()].some(
    (j) => !j.closed && j.body && j.body.focus.sweep && !j.answered,
  );
// bq: the queue's changes, one at a time (enqueue, unconfirm, clearQ,
// onQueue); live: the box's queued|running|waiting task ids, as the last
// snapshot had them
let bq = Promise.resolve(),
  live = new Set();
// the queue (one event stream: "queue" snapshots, "session" changes, the
// tasks' "line"s): this strip's tasks followed; a sweep waiting answered;
// an ended task's frames that did not land to retry. After a 507 the
// frames wait until a task leaves the queued|running|waiting set (ended
// or dropped: a slot free), not for any snapshot
// esFailures: the stream's failures in a row (retry.js's waits; its
// opening starts them over)
let esFailures = 0;
// The stream is what the page waits on for Sancho's state, said to the
// other modules as window events (none of them asks Sancho by time):
//   sancho:open     the stream (re)opened: what changed while it was not
//                   is unknown, ask again (a restart lands here too)
//   sancho:changed  a part's state changed (detail: "microcode" or
//                   "update"; Sancho's sc_events_changed): ask its route
//   sancho:state    a queue snapshot or a session change was handled
const sanchoSay = (type, detail) => dispatchEvent(new CustomEvent(type, { detail }));
function watchQ() {
  if (es) es.close();
  const me = (es = new EventSource("/api/tasks/events" + (tok ? "?token=" + tok : "")));
  me.onopen = () => {
    esFailures = 0;
    sanchoSay("sancho:open");
  };
  me.addEventListener("queue", (e) => onQueue(JSON.parse(e.data)).then(() => sanchoSay("sancho:state")));
  me.addEventListener("session", (e) => {
    onSession(JSON.parse(e.data));
    sanchoSay("sancho:state");
  });
  me.addEventListener("changed", (e) => sanchoSay("sancho:changed", JSON.parse(e.data)));
  me.addEventListener("line", (e) => {
    const d = JSON.parse(e.data);
    onLine(d.text, d.id);
  });
  // refused (Sancho holds one controller stream and two viewers': 503)
  // or failed for good: a closed EventSource does not try again by
  // itself, so this does, while it is still the page's, after the page's
  // retry wait (retry.js; never given up: the page needs the stream). A
  // dropped connection is the EventSource's own to open again
  me.onerror = () => {
    if (me.readyState === EventSource.CLOSED)
      retryPause(esFailures++).p.then(() => es === me && watchQ());
  };
}
// the box's own troubles, on every screen
const warn = (q) =>
  ($("wn").textContent = [
    q.is_park_failed
      ? "the scanner could not park: no task starts until it does (the box tries again every 5 s)"
      : "",
  ]
    .filter((x) => x)
    .join(" · "));
// a snapshot older than the one handled (review()'s, fetched before the
// stream's newer one came): stale, its states gone by. Another run's
// (Sancho started again: rev from 0, a new boot id) is never stale
function staleQ(q) {
  return q.boot === lastQ.boot && q.rev < lastQ.rev;
}
const onQueue = (q) =>
  (bq = bq
    .then(async () => {
      if (staleQ(q)) return;
      // Sancho started again (another boot id): its task ids start at 1
      // again, so the old run's tasks leave (their spools stay: their
      // files name the run)
      if (lastQ.boot !== undefined && q.boot !== lastQ.boot) newRun();
      const s = cur,
        top = Math.max(0, ...q.tasks.map((x) => x.id)),
        now = new Set(q.tasks.filter((x) => !ended(x.state)).map((x) => x.id)),
        freed = [...live].some((id) => !now.has(id));
      live = now;
      lastQ = q;
      warn(q);
      if (!s || location.hash.slice(1, 3) !== "s=") return;
      if (!ctl()) return viewerQ(q);
      if (reviewed !== s) return;
      for (const x of q.tasks) {
        if (x.strip !== s) continue;
        let j = tk.get(x.id);
        if (!j) {
          const k = kept(x.name) || {};
          j = {
            id: x.id,
            kind: x.kind,
            op: x.kind === "preview" ? "preview" : "scan",
            name: x.name,
            state: x.state,
            srv: x.state,
            frames: x.frames,
            body: k.body,
            keys: k.keys,
            sharp: k.sharp || [],
            more: k.more || [],
            wait: k.wait,
          };
          Object.assign(j, k.fm || {});
          tk.set(x.id, j);
          // ended before this page saw it: its frames not landed to retry
          // (a preview this page streams: its end is handled below)
          if (ended(x.state) && !(x.kind === "preview" && sv.live)) {
            j.closed = 1;
            j.seenEnded = 1;
            if (x.state !== "done")
              for (const n of x.frames)
                if (!landed.includes(n) && dec[n] === "confirmed")
                  failed.add(n);
            continue;
          }
        }
        j.srv = x.state;
        j.reason = x.reason;
        j.crops = x.crops;
        // when this page first saw the task wait for these crops (Sancho
        // has no clock to give): its answer timer runs from about then
        if (x.state === "waiting" && (!j.wait || j.wait[0] !== x.crops)) {
          j.wait = [x.crops, Date.now()];
          if (j.body) keep(j);
        }
        // the preview stays running here until its last line is fed
        if (j.kind !== "preview" || !ended(x.state)) j.state = x.state;
        // its data into this browser while the box holds it (before its
        // end is handled: its frames' files written as it comes)
        if (x.state !== "queued" && !tookOver.has(j.id)) pull(j);
        if (/running|waiting/.test(x.state) && !j.closed) follow(j);
        if (x.state === "waiting" && !tookOver.has(j.id)) answer(j);
        if (ended(x.state) && !j.closed && !j.ending) {
          j.ending = 1;
          done(j);
        }
      }
      // queued tasks gone from the box (dropped elsewhere); a snapshot
      // older than a task just posted does not list it yet
      for (const [id, j] of tk)
        if (
          j.state === "queued" &&
          id < top &&
          !q.tasks.some((x) => x.id === id)
        )
          tk.delete(id);
      jobs();
      drawMarks();
      if (full && freed) {
        full = 0;
        maybeStart();
      }
    })
    .catch((e) => st(e.message, 1)));
// the page's tasks of an earlier run let go: their pulls stopped (Sancho
// holds none of their records now)
function newRun() {
  for (const j of tk.values()) if (j.td && j.td.state !== "done") SD.drop(j.td);
  tk.clear();
  live = new Set();
}
const what = (j) =>
  j.kind === "preview"
    ? "preview"
    : "frame" + (j.frames.length > 1 ? "s " : " ") + j.frames.join(", ");
