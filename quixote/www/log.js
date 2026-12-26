// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const LOG_LINES_KEPT = 5000;
const LOG_VERBOSE_SETTING = "verboseLog";
const logLines = [];
const logRepeat = { key: "", source: "", count: 0, stamp: "" };
let logIsVerbose = false;

function logStamp() {
  return "[" + (performance.now() / 1000).toFixed(6).padStart(12) + "]";
}

function logPre() {
  const pane = document.getElementById("vlog");
  return logIsVerbose && pane ? pane.querySelector("pre") : null;
}

function logRepeatText() {
  return logRepeat.stamp + " " + logRepeat.source + ": last message repeated " + logRepeat.count + " times";
}

function logPendingLine(pre) {
  let pending = pre.querySelector("span");
  if (!pending) pending = pre.appendChild(document.createElement("span"));
  return pending;
}

function logShowAll() {
  const pre = logPre();
  if (!pre) return;
  pre.textContent = "";
  for (const line of logLines) pre.append(line + "\n");
  logPendingLine(pre).textContent = logRepeat.count ? logRepeatText() : "";
}

function logCommit(line) {
  logLines.push(line);
  const pre = logPre();
  if (pre) pre.insertBefore(document.createTextNode(line + "\n"), logPendingLine(pre));
  if (logLines.length <= LOG_LINES_KEPT) return;
  const dropped = logLines.length - LOG_LINES_KEPT;
  logLines.splice(0, dropped);
  if (pre) for (let k = 0; k < dropped; k++) pre.firstChild.remove();
}

const ENGINE_CALLS_ABOUT_LOGS = new Set(["logIndex", "logRead"]);
const NO_SCAN_LOG = "";
function logSay(source, text, scanIdOrUndefined) {
  const isOnThePage = typeof scanLogMessage === "function";
  if (isOnThePage) scanLogMessage(source, text, scanIdOrUndefined);
  for (const part of String(text).split("\n")) {
    if (part.trim() === "") continue;
    const key = source + ": " + part,
      pre = logPre();
    if (key === logRepeat.key) {
      logRepeat.count++;
      logRepeat.stamp = logStamp();
      if (pre) logPendingLine(pre).textContent = logRepeatText();
      continue;
    }
    if (logRepeat.count) logCommit(logRepeatText());
    Object.assign(logRepeat, { key, source, count: 0, stamp: "" });
    if (pre) logPendingLine(pre).textContent = "";
    logCommit(logStamp() + " " + key);
  }
}

function originalOf(error) {
  const first = (error && error.cause) || error;
  return (first && first.message) || String(first);
}
function errorNotIn(said, error) {
  const original = originalOf(error);
  return said.includes(original) ? undefined : original;
}
let plainTextOfThisTurn = null;
function plainInsteadOf(error, plainText) {
  const made = (plainTextOfThisTurn = { plainText, error: errorNotIn(plainText, error) });
  queueMicrotask(() => {
    if (plainTextOfThisTurn === made) plainTextOfThisTurn = null;
  });
  return plainText;
}
function takeTheErrorBehind(said) {
  if (!plainTextOfThisTurn || plainTextOfThisTurn.plainText !== said) return undefined;
  const { error } = plainTextOfThisTurn;
  plainTextOfThisTurn = null;
  return error;
}

function plainAfterLog(source, error, plainText, scanIdOrUndefined) {
  if (!(error && error.isLogged)) logSay(source, (error && error.message) || String(error), scanIdOrUndefined);
  return plainInsteadOf(error, plainText);
}

function engineCallIsAbout(scanIdOrUndefined, answer) {
  if (scanIdOrUndefined !== undefined) calls.get(cid)[3] = scanIdOrUndefined;
  return answer;
}
function engineRefusal(op, text, detail, scanIdOrUndefined) {
  logSay("engine", op + ": " + text + (detail ? " (" + detail + ")" : ""),
    ENGINE_CALLS_ABOUT_LOGS.has(op) ? NO_SCAN_LOG : scanIdOrUndefined);
  return Object.assign(new Error(text), { fromEngine: !detail, op, isLogged: true });
}

function textForUser(error, plainText) {
  if (error && error.fromEngine) return plainInsteadOf(error, plainText);
  const original = (error && error.message) || String(error);
  return plainInsteadOf(error, original);
}

function logSetVerbose(on) {
  logIsVerbose = on;
  try {
    if (on) localStorage.setItem(LOG_VERBOSE_SETTING, "1");
    else localStorage.removeItem(LOG_VERBOSE_SETTING);
  } catch {
    logSay("log", "localStorage unavailable: setting not kept");
  }
  const pane = document.getElementById("vlog");
  if (!pane) return;
  pane.hidden = !on;
  logShowAll();
}

function logIsVerboseKept() {
  try {
    return localStorage.getItem(LOG_VERBOSE_SETTING) === "1";
  } catch {
    return false;
  }
}

function logWire() {
  const isKept = logIsVerboseKept();
  const button = document.getElementById("verbose");
  if (button) {
    toggleSet(button, isKept);
    toggleWire(button, logSetVerbose);
  }
  logSetVerbose(isKept);
  logSay("log", "page loaded: " + navigator.userAgent);
}

document.addEventListener("DOMContentLoaded", logWire);
