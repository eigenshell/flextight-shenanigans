// SPDX-License-Identifier: GPL-2.0-or-later
// Times the user sees: a countdown on screen, a step that starts by
// itself unless the user says no. With retry.js the only module allowed
// a timer (quixote/lint-timers.sh). Never a wait for state: what changes
// says so (the engine: ftIdle, index.html; the preview: pvHeld,
// review_preview.js; Sancho: its event stream, review_queue.js's
// "sancho:*" events; the spool: stream.js's events).
// index.html loads it deferred, first; stream.js's worker loads it too.
"use strict";

// fn once ms have passed -> cancel()
function clockAfter(ms, fn) {
  const t = setTimeout(fn, ms);
  return () => clearTimeout(t);
}

// fn every ms -> cancel()
function clockEvery(ms, fn) {
  const t = setInterval(fn, ms);
  return () => clearInterval(t);
}

// fn on the event loop's next turn, after the tasks already queued (the
// socket's messages in hand: one flush and one ack for all of them) ->
// cancel()
function nextTurn(fn) {
  return clockAfter(0, fn);
}
