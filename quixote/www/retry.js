// SPDX-License-Identifier: GPL-2.0-or-later
// The page's one retry policy: after a failure, the waits before each try
// again. Everything on the page that tries again takes its waits from
// here and keeps none of its own: the data socket's pulls (stream.js, its
// worker gets them with each open) and the queue's event stream
// (review_queue.js). A try that works starts the waits over. A caller
// that can give up does so once every wait is used (a pull: the box
// keeps the task, a reload goes on from it); one the page cannot do
// without (the queue's event stream) keeps the last wait from then on.
// index.html loads it deferred, before stream.js.
"use strict";

const RETRY = {
  // the waits in order, ms: about 9 min in all, under Sancho's
  // SC_DATA_READER_TIMEOUT_MS of 11 (a task whose data has no reader that
  // long fails on the box). The tests shorten them
  waitsMs: [1e3, 2e3, 5e3, 1e4, 2e4, 3e4, 6e4, 6e4, 12e4, 24e4],
};

// the wait before the next try after `failures` failures in a row (0: the
// first wait); past the list, its last wait
function retryWaitMs(failures) {
  const waits = RETRY.waitsMs;
  return waits[Math.min(failures, waits.length - 1)];
}
