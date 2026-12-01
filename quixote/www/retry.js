// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const RETRY = {
  waitsMs: [1e3, 2e3, 5e3, 1e4, 2e4, 3e4, 6e4, 6e4, 12e4, 24e4],
};

function retryWaitMs(failuresInARow, waitsMs = RETRY.waitsMs) {
  return waitsMs[Math.min(failuresInARow, waitsMs.length - 1)];
}

function retryPause(failuresInARow, waitsMs = RETRY.waitsMs) {
  let timer = 0,
    resolveNow = null;
  const waitOver = new Promise((resolve) => {
    resolveNow = resolve;
    timer = setTimeout(resolve, retryWaitMs(failuresInARow, waitsMs));
  });
  return { p: waitOver, wake: () => (clearTimeout(timer), resolveNow()) };
}
