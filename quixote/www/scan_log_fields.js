// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const SCAN_LOG_COPY_DEPTH_MOST = 100;
const SCAN_LOG_ITEMS_MOST = 1000;
const scanLogMore = (count) => "\u2026 " + count + " more";

function scanLogTextOf(value) {
  try {
    return Array.isArray(value) ? "Array(" + value.length + ")" : String(value);
  } catch {
    try {
      return Object.prototype.toString.call(value);
    } catch {
      return "unreadable";
    }
  }
}
function scanLogClean(text) {
  const withoutOurs = sessionToken ? text.replaceAll(sessionToken, "[token]") : text;
  return scanLogCut(withoutOurs.replace(/token=[^&" ]*/g, "token=[token]"), SCAN_LOG_TEXT_BYTES_MOST);
}
function scanLogListCopied(value, holders, line) {
  const copy = [];
  for (let at = 0; at < value.length; at++) {
    if (line.itemsLeft === 0) {
      copy.push(scanLogMore(value.length - at));
      break;
    }
    line.itemsLeft--;
    copy.push(scanLogCopy(value[at], holders, line));
  }
  return copy;
}
function scanLogPairsCopied(value, holders, line) {
  const copy = Object.create(null),
    keys = Object.keys(value);
  for (const [at, key] of keys.entries()) {
    if (line.itemsLeft === 0) {
      copy["\u2026"] = scanLogMore(keys.length - at);
      break;
    }
    const item = value[key];
    if (item === undefined) continue;
    line.itemsLeft--;
    copy[scanLogClean(key)] = scanLogCopy(item, holders, line);
  }
  return copy;
}
function scanLogCopy(value, holders, line) {
  if (value === null || value === undefined || typeof value === "boolean") return value ?? null;
  if (typeof value === "number") return Number.isFinite(value) ? value : null;
  const isTyped = ArrayBuffer.isView(value) && !(value instanceof DataView);
  if (isTyped && value.length > SCAN_LOG_ITEMS_MOST) return value.constructor.name + "(" + value.length + ")";
  const isList = Array.isArray(value) || isTyped,
    isWritten = typeof value === "object" && !(value instanceof Error) &&
      !holders.includes(value) && holders.length < SCAN_LOG_COPY_DEPTH_MOST &&
      (isList || Object.keys(value).length > 0 || [Object.prototype, null].includes(Object.getPrototypeOf(value)));
  if (!isWritten) return scanLogClean(scanLogTextOf(value));
  return (isList ? scanLogListCopied : scanLogPairsCopied)(value, [...holders, value], line);
}
function scanLogFieldNames(fields) {
  try {
    return Object.keys(fields);
  } catch {
    return [];
  }
}
function scanLogFieldCopied(fields, name, line) {
  let value;
  try {
    value = fields[name];
    return value === undefined ? undefined : scanLogCopy(value, [], line);
  } catch {
    return scanLogClean(scanLogTextOf(value));
  }
}
function scanLogFieldsCopied(fields) {
  const copy = Object.create(null),
    names = scanLogFieldNames(fields),
    line = { itemsLeft: SCAN_LOG_ITEMS_MOST };
  for (const name of names.slice(0, SCAN_LOG_ITEMS_MOST)) {
    const value = scanLogFieldCopied(fields, name, line);
    if (value !== undefined) copy[scanLogClean(name)] = value;
  }
  if (names.length > SCAN_LOG_ITEMS_MOST) copy["\u2026"] = scanLogMore(names.length - SCAN_LOG_ITEMS_MOST);
  return copy;
}
