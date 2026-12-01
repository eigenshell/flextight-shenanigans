// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

function clockAfter(delayMs, callback) {
  const timer = setTimeout(callback, delayMs);
  return () => clearTimeout(timer);
}

function clockEvery(periodMs, callback) {
  const timer = setInterval(callback, periodMs);
  return () => clearInterval(timer);
}

function nextTurn(callback) {
  return clockAfter(0, callback);
}
