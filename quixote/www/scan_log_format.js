// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const SCAN_LOG_FILE_START = new Uint8Array([0x76, 0x64, 0x6c, 0x6f, 0x67, 0, 1, 0x0a]);
const SCAN_LOG_RECORD = { word: 1, block: 2, kind: 3, firstLine: 16 };
const SCAN_LOG_VALUE = { null: 0, false: 1, true: 2, signed: 3, float: 4, word: 5, text: 6, list: 7, pairs: 8, smallWhole: 128 };
const SCAN_LOG_WORD_BYTES_MOST = 64;
const SCAN_LOG_WORDS_IN_A_BLOCK = 4096;
const SCAN_LOG_NESTING_MOST = 8;
const SCAN_LOG_TEXT_BYTES_MOST = 65536;
const SCAN_LOG_WHOLE_NUMBER_MOST = 2 ** 53;
const SCAN_LOG_UTF8_BYTES_PER_UNIT_MOST = 3;

const scanLogUtf8 = new TextEncoder();
function scanLogCut(text, mostBytes) {
  if (text.length * SCAN_LOG_UTF8_BYTES_PER_UNIT_MOST <= mostBytes) return text;
  return text.slice(0, scanLogUtf8.encodeInto(text, new Uint8Array(mostBytes)).read);
}
function scanLogBytesJoined(parts) {
  const joined = new Uint8Array(parts.reduce((sum, part) => sum + part.length, 0));
  let at = 0;
  for (const part of parts) {
    joined.set(part, at);
    at += part.length;
  }
  return joined;
}
function scanLogVarint(number) {
  const bytes = [];
  let left = BigInt(number);
  while (left >= 128n) {
    bytes.push(Number(left & 127n) | 128);
    left >>= 7n;
  }
  bytes.push(Number(left));
  return bytes;
}
function scanLogSigned(number) {
  const whole = BigInt(number);
  return scanLogVarint(whole >= 0n ? whole * 2n : whole * -2n - 1n);
}
const scanLogFloat = (number) => new Uint8Array(new Float64Array([number]).buffer);
const scanLogRecord = (opcode, payload) => [...scanLogVarint(opcode), ...scanLogVarint(payload.length), ...payload];

function scanLogBlock(blockNumber, startMs) {
  const words = new Map(),
    kinds = new Map();
  let previousMs = startMs,
    linesInBlock = 0,
    records = [];

  function word(text) {
    let number = words.get(text);
    if (number === undefined) {
      number = words.size;
      words.set(text, number);
      records.push(scanLogRecord(SCAN_LOG_RECORD.word, scanLogUtf8.encode(text)));
    }
    return scanLogVarint(number);
  }
  const nameWord = (name) => word(scanLogCut(name, SCAN_LOG_WORD_BYTES_MOST));
  function text(value) {
    const cut = scanLogCut(value, SCAN_LOG_TEXT_BYTES_MOST),
      bytes = scanLogUtf8.encode(cut),
      isWord = words.has(cut) || (bytes.length <= SCAN_LOG_WORD_BYTES_MOST && words.size < SCAN_LOG_WORDS_IN_A_BLOCK);
    return isWord ? [[SCAN_LOG_VALUE.word, ...word(cut)]] : [[SCAN_LOG_VALUE.text, ...scanLogVarint(bytes.length)], bytes];
  }
  function number(value) {
    if (!Number.isFinite(value)) return [[SCAN_LOG_VALUE.null]];
    if (!Number.isInteger(value) || Math.abs(value) > SCAN_LOG_WHOLE_NUMBER_MOST)
      return [[SCAN_LOG_VALUE.float], scanLogFloat(value)];
    if (value >= 0 && value < SCAN_LOG_VALUE.smallWhole) return [[SCAN_LOG_VALUE.smallWhole + value]];
    return [[SCAN_LOG_VALUE.signed, ...scanLogSigned(value)]];
  }
  const fitsAWord = (key) => scanLogCut(key, SCAN_LOG_WORD_BYTES_MOST) === key;
  function container(value, depth) {
    if (depth > SCAN_LOG_NESTING_MOST || !(Array.isArray(value) || Object.keys(value).every(fitsAWord)))
      return text(JSON.stringify(value));
    if (Array.isArray(value))
      return [[SCAN_LOG_VALUE.list, ...scanLogVarint(value.length)], ...value.flatMap((item) => valueParts(item, depth + 1))];
    const pairs = Object.entries(value);
    return [[SCAN_LOG_VALUE.pairs, ...scanLogVarint(pairs.length)],
            ...pairs.flatMap(([key, item]) => [word(key), ...valueParts(item, depth + 1)])];
  }
  function valueParts(value, depth) {
    if (value === null || value === undefined) return [[SCAN_LOG_VALUE.null]];
    if (typeof value === "boolean") return [[value ? SCAN_LOG_VALUE.true : SCAN_LOG_VALUE.false]];
    if (typeof value === "number") return number(value);
    if (typeof value === "string") return text(value);
    return container(value, depth);
  }
  function kindNumber(topic, names) {
    const key = JSON.stringify([topic, ...names]);
    let kind = kinds.get(key);
    if (kind === undefined) {
      const [topicWord, ...nameWords] = [topic, ...names].map(nameWord);
      kind = kinds.size;
      kinds.set(key, kind);
      records.push(scanLogRecord(SCAN_LOG_RECORD.kind,
        [...topicWord, ...scanLogVarint(names.length), ...nameWords.flat()]));
    }
    return kind;
  }
  function causeBytes(cause, line) {
    if (cause.block === blockNumber) return scanLogVarint(2 * (line - cause.line));
    return [...scanLogVarint(2 * cause.block + 1), ...scanLogVarint(cause.line)];
  }

  return {
    begin: () => new Uint8Array(scanLogRecord(SCAN_LOG_RECORD.block,
      [...scanLogVarint(blockNumber), ...scanLogVarint(startMs)])),
    line(entry) {
      records = [];
      const kind = kindNumber(entry.topic, Object.keys(entry.fields)),
        id = { block: blockNumber, line: ++linesInBlock },
        isEarlier = (cause) => !!cause && (cause.block !== blockNumber || cause.line < id.line),
        causes = entry.causes.map((cause) => cause.id).filter(isEarlier),
        payload = scanLogBytesJoined([
          [...scanLogSigned(entry.t - previousMs), ...scanLogVarint(causes.length),
           ...causes.flatMap((cause) => causeBytes(cause, id.line))],
          ...Object.values(entry.fields).flatMap((value) => valueParts(value, 1))]);
      previousMs = entry.t;
      entry.id = id;
      records.push([...scanLogVarint(SCAN_LOG_RECORD.firstLine + kind), ...scanLogVarint(payload.length)], payload);
      return scanLogBytesJoined(records);
    },
  };
}
