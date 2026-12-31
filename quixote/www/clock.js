// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const localClock = () => {
  const d = new Date();
  return [d.getFullYear(), d.getMonth() + 1, d.getDate(), d.getHours(), d.getMinutes(), d.getSeconds()];
};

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
