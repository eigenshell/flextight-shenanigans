// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const SCAN_LOG_LINES_WAITING_MOST = 50000;
const SCAN_LOG_LINES_NOT_STARTED_MOST = 1000;
const SCAN_LOG_SCANS_NOT_STARTED_MOST = 100;
const SCAN_LOG_FOCUS_MAP_AS_IN_ITS_CAUSE = "as in its cause";
const SCAN_LOG_PAUSES_BY_FAILURES_IN_A_ROW_MS = [8000, 8000, 16000, 32000, 60000];
const SCAN_LOG_PLACE_AGAIN_AFTER_MS = 8000;
const SCAN_LOG_WAITS_FOR_OTHERS_MOST_MS = 2000;
const scanLogName = (number) => (number === 1 ? "scan.log" : "scan_" + number + ".log");

let scanLogActor = "button";
const actedBy = () => scanLogActor;
function asActor(actor, run) {
  const before = scanLogActor;
  scanLogActor = actor;
  try {
    return run();
  } finally {
    scanLogActor = before;
  }
}

const scanLogEntries = new WeakSet();
function scanLogCausesCopied(causes) {
  try {
    return [...causes].filter((cause) => scanLogEntries.has(cause));
  } catch {
    return [];
  }
}

let scanLogLinesMade = 0;
function scanLogEntry(topic, fields, causes) {
  const entry = { t: Date.now(), order: ++scanLogLinesMade, topic: scanLogClean(scanLogTextOf(topic)),
                  fields: scanLogFieldsCopied(fields), causes: scanLogCausesCopied(causes), preview: 0, id: null, file: null };
  scanLogEntries.add(entry);
  return entry;
}
const scanLogLines = (most) => ({ waiting: [], latest: new Map(), dropped: 0, most });
const scanLogLatestKey = (topic, frame) => JSON.stringify([topic, frame]);
const scanLogFramesOf = ({ frame, frames }) =>
  [frame, ...(Array.isArray(frames) ? frames : [])].filter((n) => typeof n === "number");
function scanLogNoteLatest(lines, entry) {
  for (const frame of [null, ...scanLogFramesOf(entry.fields)]) {
    const key = scanLogLatestKey(entry.topic, frame),
      known = lines.latest.get(key);
    if (!known || known.order < entry.order) lines.latest.set(key, entry);
  }
}
function scanLogKeepTheNewest(lines) {
  const tooMany = lines.waiting.length - lines.most;
  if (tooMany <= 0) return;
  for (const entry of lines.waiting.splice(0, tooMany)) entry.causes = [];
  lines.dropped += tooMany;
}
function scanLogMove(from, log, preview) {
  for (const entry of from.waiting) {
    entry.preview = preview;
    scanLogNoteLatest(log, entry);
  }
  log.waiting = [...log.waiting, ...from.waiting].sort((a, b) => a.order - b.order);
  log.dropped += from.dropped;
  from.waiting = [];
  from.dropped = 0;
  scanLogKeepTheNewest(log);
  scanLogWriteLater(log);
}

const scanLogs = new Set(),
  scanLogPlaces = new Map(),
  scanLogStarts = new Map(),
  scanLogsNotStarted = new Map(),
  scanLogFoldersDiscarded = new Set(),
  scanLogStartsUnderWay = new Set();
const scanLogNew = (dir, folder) => Object.assign(scanLogLines(SCAN_LOG_LINES_WAITING_MOST), {
  dir, folder, name: "", bytes: 0, block: null, file: null, refused: new Map(), unsure: null, failuresInARow: 0,
  failed: { times: 0, why: "" }, isDropped: false, busy: Promise.resolve(), queued: null, cancelTimer: null,
  lockAsked: new AbortController(), writable: null, batch: null, discard: null, focusMapLine: null });

const scanLogIsDiscarded = (scanId) => [scanId, scanFolderKnownOf(scanId)].some((folder) => scanLogFoldersDiscarded.has(folder));
function scanLogLinesOf(scanId) {
  const place = scanLogPlaces.get(scanId),
    start = scanLogStarts.get(scanId);
  if (start) return start.lines;
  if (place) return place.log;
  if (scanLogIsDiscarded(scanId)) return scanLogLines(0);
  if (!scanLogsNotStarted.has(scanId)) {
    if (scanLogsNotStarted.size >= SCAN_LOG_SCANS_NOT_STARTED_MOST) scanLogsNotStarted.delete(scanLogsNotStarted.keys().next().value);
    scanLogsNotStarted.set(scanId, scanLogLines(SCAN_LOG_LINES_NOT_STARTED_MOST));
  }
  return scanLogsNotStarted.get(scanId);
}
function scanLog(scanId, topic, fields = {}, causes = []) {
  return scanLogAdd(scanId, scanLogEntry(topic, fields, causes));
}
function scanLogAdd(scanId, entry) {
  const lines = scanLogLinesOf(scanId),
    place = scanLogPlaces.get(scanId);
  if (place && place.log === lines) entry.preview = place.preview;
  const newestBefore = lines.waiting.findLastIndex((waiting) => waiting.order < entry.order);
  lines.waiting.splice(newestBefore + 1, 0, entry);
  scanLogNoteLatest(lines, entry);
  scanLogKeepTheNewest(lines);
  if (scanLogs.has(lines)) scanLogWriteLater(lines);
  return entry;
}
function scanLogCountDropped(scanId, count) {
  const lines = scanLogLinesOf(scanId);
  lines.dropped += count;
  if (scanLogs.has(lines)) scanLogWriteLater(lines);
}
function reviewLog(topic, fields, causes) {
  const scanId = scanIdOfTheReview();
  return scanId ? scanLog(scanId, topic, fields, causes) : null;
}
function scanLogLatest(scanId, topic, frameOrNull = null) {
  const start = scanLogStarts.get(scanId),
    place = scanLogPlaces.get(scanId),
    lines = start ? start.lines : place ? place.log : scanLogsNotStarted.get(scanId),
    key = scanLogLatestKey(topic, frameOrNull);
  return (lines && lines.latest.get(key)) || (start && start.before && start.before.latest.get(key)) || null;
}

async function scanLogEndsWithin(mostMs, work) {
  let cancel;
  const isOver = await Promise.race([
    work.then(() => true, () => true),
    new Promise((resolve) => (cancel = clockAfter(mostMs, () => resolve(false))))]);
  cancel();
  return isOver;
}
function scanLogStopTimer(log) {
  if (log.cancelTimer) log.cancelTimer();
  log.cancelTimer = null;
}
function scanLogDrop(log) {
  log.isDropped = true;
  scanLogs.delete(log);
  for (const [scanId, place] of scanLogPlaces) if (place.log === log) scanLogPlaces.delete(scanId);
  scanLogStopTimer(log);
  log.waiting = [];
  log.latest.clear();
  log.lockAsked.abort();
  if (log.writable) log.writable.abort().catch(() => {});
}
const scanLogWaitingUpTo = (log, lastOrder) => log.waiting.filter((entry) => entry.order <= lastOrder);
const scanLogHasNews = (log, lastOrder = Infinity) => (log.waiting.length > 0 && log.waiting[0].order <= lastOrder) || log.failed.times > 0 || log.dropped > 0;
function scanLogWriteLater(log) {
  if (log.cancelTimer || log.isDropped || !scanLogHasNews(log)) return;
  log.cancelTimer = clockAfter(retryWaitMs(log.failuresInARow, SCAN_LOG_PAUSES_BY_FAILURES_IN_A_ROW_MS), () => {
    log.cancelTimer = null;
    scanLogWrite(log);
  });
}
function scanLogInTurn(log, run) {
  const done = log.busy.then(run).catch(() => {});
  log.busy = done;
  return done;
}
async function scanLogStartsPlaced() {
  let turn, isInTime;
  do {
    turn = scanLogStartsInTurn;
    isInTime = await scanLogEndsWithin(SCAN_LOG_WAITS_FOR_OTHERS_MOST_MS, turn);
  } while (isInTime && turn !== scanLogStartsInTurn);
}
function scanLogWrite(log) {
  if (!log.queued)
    log.queued = scanLogInTurn(log, async () => {
      log.queued = null;
      await scanLogStartsPlaced();
      if (log.isDropped || !scanLogHasNews(log)) return;
      const lastOrder = scanLogLinesMade;
      scanLogStopTimer(log);
      try {
        await scanLogUnderItsLock(log, () => scanLogAppend(log, lastOrder));
      } catch (e) {
        log.failed = { times: log.failed.times + 1, why: (e && e.message) || scanLogTextOf(e) };
        log.failuresInARow++;
        scanLogStopTimer(log);
      }
      scanLogWriteLater(log);
    });
  return log.queued;
}
const scanLogUnderItsLock = (log, run) =>
  navigator.locks
    ? navigator.locks.request("scan-log:" + log.folder, { signal: log.lockAsked.signal }, run)
    : run();

const isMissingError = (e) => e.name === "NotFoundError";
async function scanLogFolderOrNull(log) {
  if ((await log.dir.queryPermission({ mode: "readwrite" })) !== "granted")
    throw new DOMException("no access to the folder", "NotAllowedError");
  const scans = await log.dir.getDirectoryHandle("scans");
  try {
    return await scans.getDirectoryHandle(log.folder);
  } catch (e) {
    if (isMissingError(e) || e.name === "TypeMismatchError") return null;
    throw e;
  }
}
async function scanLogFileOrNull(folder, name) {
  try {
    return await (await folder.getFileHandle(name)).getFile();
  } catch (e) {
    if (isMissingError(e)) return null;
    throw e;
  }
}
const scanLogBytes = async (blob) => new Uint8Array(await blob.arrayBuffer());

const SCAN_LOG_NOTHING_YET = { whole_bytes: 0, last_block: 0, topics: {}, frames: {}, end: "whole" };
async function scanLogIndexOrWhyRefused(folder, name, known) {
  let file;
  try {
    file = await scanLogFileOrNull(folder, name);
  } catch (e) {
    if (e.name === "TypeMismatchError") return { why: "a folder, not a file" };
    throw e;
  }
  if (!file || !file.size) return { index: SCAN_LOG_NOTHING_YET };
  const { size } = file;
  if (known && known.size === size) return known;
  try {
    const index = await ft("logIndex", await scanLogBytes(file));
    return index.end === "malformed" ? { why: "malformed after " + index.whole_bytes + " bytes", size } : { index };
  } catch (e) {
    if (e.fromEngine) return { why: e.message, size };
    throw e;
  }
}
function scanLogTakeLatestFrom(log, index) {
  for (const [key, entry] of log.latest) if (entry.id) log.latest.delete(key);
  const take = (topic, frame, text) => {
    const key = scanLogLatestKey(topic, frame),
      [block, line] = text.split(".").map(Number);
    if (log.latest.has(key)) return;
    const entry = { topic, order: 0, id: { block, line }, file: log.file };
    scanLogEntries.add(entry);
    log.latest.set(key, entry);
  };
  for (const [topic, id] of Object.entries(index.topics)) take(topic, null, id);
  for (const [frame, topics] of Object.entries(index.frames))
    for (const [topic, id] of Object.entries(topics)) take(topic, Number(frame), id);
}
async function scanLogReadTheNewestUsable(log, folder) {
  const existing = [...(await libList(folder)).keys()].map(libLogNumber).filter(Boolean).sort((a, b) => a - b),
    newest = existing.at(-1) ?? 0;
  for (const number of [...existing, newest + 1]) {
    const name = scanLogName(number),
      known = log.refused.get(name),
      { why, size, index } = await scanLogIndexOrWhyRefused(folder, name, known);
    if (why) {
      if (!known || known.why !== why) log.refused.set(name, { why, size, isTold: false });
      continue;
    }
    log.refused.delete(name);
    if (number < newest) continue;
    const holdsWhatWeWrote = !!log.file && log.name === name && index.whole_bytes >= log.bytes;
    if (!holdsWhatWeWrote) log.file = {};
    Object.assign(log, { name, bytes: index.whole_bytes, block: null });
    scanLogTakeLatestFrom(log, index);
    return { nextBlock: index.last_block + 1, isCutOff: index.end === "cut_off" };
  }
  throw new Error("no usable log in the folder");
}
async function scanLogWhereToGoOn(log, folder) {
  const file = log.block && (await scanLogFileOrNull(folder, log.name));
  if (file && file.size === log.bytes) return { nextBlock: 0, isCutOff: false };
  return scanLogReadTheNewestUsable(log, folder);
}

function scanLogOwnLines(log) {
  const refused = [...log.refused].filter(([, { isTold }]) => !isTold),
    { times, why } = log.failed,
    lines = log.dropped;
  return {
    refused, times, dropped: lines,
    before: refused.map(([file, { why }]) => scanLogEntry("log.other_file", { file, why }, [])),
    after: [...(times ? [scanLogEntry("log.write_failed", { times, why }, [])] : []),
            ...(lines ? [scanLogEntry("log.dropped", { lines }, [])] : [])],
  };
}
function scanLogFocusMapOnce(log, entry) {
  const { focus_map: focusMap } = entry.fields,
    isRead = entry.topic === "start.scan" && typeof focusMap === "string" && focusMap !== SCAN_LOG_UNREADABLE,
    known = log.focusMapLine;
  if (!isRead) return entry;
  if (known && known.file === log.file && known.fields.focus_map === focusMap)
    return { fields: { ...entry.fields, focus_map: SCAN_LOG_FOCUS_MAP_AS_IN_ITS_CAUSE }, causes: [...entry.causes, known] };
  log.focusMapLine = entry;
  return entry;
}
function scanLogEncode(log, nextBlock, lastOrder) {
  const own = scanLogOwnLines(log),
    batch = { name: log.name, position: log.bytes, lines: scanLogWaitingUpTo(log, lastOrder), own },
    entries = [...own.before, ...batch.lines, ...own.after],
    parts = [];
  if (nextBlock) {
    const { t } = entries[0];
    log.block = scanLogBlock(nextBlock, t);
    if (!log.bytes) parts.push(SCAN_LOG_FILE_START);
    parts.push(log.block.begin());
  }
  for (const entry of entries) {
    const { preview } = entry,
      { fields, causes } = scanLogFocusMapOnce(log, entry),
      isAboutThePreview = preview && !("frame" in fields || "frames" in fields || "preview" in fields),
      line = { t: entry.t, topic: entry.topic, fields: isAboutThePreview ? { ...fields, preview } : fields,
               causes: causes.filter((cause) => cause.file === log.file) };
    parts.push(log.block.line(line));
    entry.id = line.id;
    entry.file = log.file;
  }
  batch.data = scanLogBytesJoined(parts);
  return batch;
}
function scanLogWritten(log, { position, data, lines, own }) {
  const written = new Set(lines),
    left = log.waiting.filter((entry) => !written.has(entry)),
    droppedThoughWritten = lines.length - (log.waiting.length - left.length);
  for (const entry of lines) entry.causes = [];
  log.waiting = left;
  log.dropped -= own.dropped + droppedThoughWritten;
  log.failed.times -= own.times;
  log.failuresInARow = 0;
  for (const [, file] of own.refused) file.isTold = true;
  log.bytes = position + data.length;
}
function scanLogNotWritten(log, lines) {
  log.block = null;
  for (const entry of lines) entry.id = entry.file = null;
}
async function scanLogIsInTheFile(folder, { name, position, data }) {
  const file = await scanLogFileOrNull(folder, name);
  if (!file || file.size < position + data.length) return false;
  const there = await scanLogBytes(file.slice(position, position + data.length));
  return there.every((byte, at) => byte === data[at]);
}
async function scanLogSettle(log, folder) {
  const batch = log.unsure;
  if (await scanLogIsInTheFile(folder, batch)) scanLogWritten(log, batch);
  else scanLogNotWritten(log, batch.lines);
  log.unsure = null;
}
async function scanLogAppend(log, lastOrder) {
  if (log.isDropped) return;
  const folder = await scanLogFolderOrNull(log);
  if (!folder) return scanLogDrop(log);
  if (log.unsure) await scanLogSettle(log, folder);
  const { nextBlock, isCutOff } = await scanLogWhereToGoOn(log, folder);
  if (log.isDropped || !scanLogHasNews(log, lastOrder)) return;
  const { name } = log,
    isMadeHere = log.bytes === 0 && !(await scanLogFileOrNull(folder, name));
  log.batch = null;
  try {
    log.writable = await (await folder.getFileHandle(name, { create: true })).createWritable({ keepExistingData: true });
    if (log.isDropped) await log.writable.abort();
    else await scanLogWriteInto(log, folder, { nextBlock, isCutOff, lastOrder });
  } finally {
    log.writable = null;
    const isTooLate = !!log.discard && log.discard.isGivenUp;
    if (isTooLate && isMadeHere && navigator.locks) await scanLogRemoveOurs(folder, name, log.batch).catch(() => {});
  }
}
async function scanLogRemoveOurs(folder, name, batch) {
  const file = await scanLogFileOrNull(folder, name),
    holdsOnlyOurs = !!file && (file.size === 0 ||
      (!!batch && file.size === batch.data.length && (await scanLogIsInTheFile(folder, batch))));
  if (holdsOnlyOurs) await folder.removeEntry(name);
}
async function scanLogWriteInto(log, folder, { nextBlock, isCutOff, lastOrder }) {
  const { writable } = log;
  let batch = null,
    isClosing = false;
  try {
    if (isCutOff) await writable.truncate(log.bytes);
    batch = log.batch = scanLogEncode(log, nextBlock, lastOrder);
    await writable.write({ type: "write", position: batch.position, data: batch.data });
    isClosing = true;
    await writable.close();
  } catch (e) {
    if (isClosing) {
      log.unsure = batch;
      await scanLogSettle(log, folder).catch(() => {});
      const wasWrittenAllTheSame = !log.unsure && !!log.block;
      if (wasWrittenAllTheSame) return;
    } else {
      scanLogNotWritten(log, batch ? batch.lines : log.waiting);
      await writable.abort().catch(() => {});
    }
    throw e;
  }
  scanLogWritten(log, batch);
}

async function scanLogFind(dir, folder) {
  for (const log of scanLogs)
    if (log.folder === folder && (await isSameLibrary(log.dir, dir).catch(() => false)) && !log.isDropped) return log;
  return null;
}
let scanLogStartsInTurn = Promise.resolve(),
  scanLogDiscardsUnderWay = 0;
async function scanLogPlaceIt(start) {
  const { scanId, dir } = start,
    { folder, preview } = await libPlace(scanId, dir),
    found = await scanLogFind(dir, folder),
    known = found && !found.isDropped ? found : null,
    log = known || scanLogNew(dir, folder);
  if (start.isOver) return;
  start.isOver = true;
  scanLogStartsUnderWay.delete(start);
  scanLogs.add(log);
  log.dir = dir;
  if (scanLogStarts.get(scanId) === start) {
    scanLogStarts.delete(scanId);
    scanLogPlaces.set(scanId, { log, preview });
  }
  scanLogMove(start.lines, log, preview);
  if (!known && !start.isNewScan) scanLogReadLatest(log);
}
const scanLogReadLatest = (log) =>
  scanLogInTurn(log, () => scanLogUnderItsLock(log, async () => {
    const folder = !log.isDropped && (await scanLogFolderOrNull(log));
    if (folder) await scanLogReadTheNewestUsable(log, folder);
  }));
function scanLogTryToPlace(start) {
  scanLogStopTimer(start);
  scanLogStartsInTurn = scanLogStartsInTurn.then(async () => {
    if (start.isOver) return;
    try {
      await scanLogPlaceIt(start);
    } catch {
      if (!start.isOver && !start.cancelTimer)
        start.cancelTimer = clockAfter(SCAN_LOG_PLACE_AGAIN_AFTER_MS, () => scanLogTryToPlace(start));
    }
  });
  return scanLogStartsInTurn;
}
async function scanLogStart(scanId, isNewScan, dir = lib.dir) {
  if (!dir) return;
  let start = scanLogStarts.get(scanId);
  const place = scanLogPlaces.get(scanId),
    mayBeDiscarded = scanLogDiscardsUnderWay > 0,
    isStarted = !start && !!place && place.log.dir === dir && !mayBeDiscarded;
  if (!isStarted && (!start || start.dir !== dir || mayBeDiscarded)) {
    const before = place && place.log.dir.name === dir.name && !mayBeDiscarded ? place.log : null;
    start = { scanId, dir, isNewScan, before, isOver: false, cancelTimer: null, lines: scanLogLines(SCAN_LOG_LINES_WAITING_MOST) };
    const notStarted = scanLogsNotStarted.get(scanId);
    if (notStarted) Object.assign(start.lines, notStarted, { most: SCAN_LOG_LINES_WAITING_MOST });
    scanLogsNotStarted.delete(scanId);
    for (const folder of [scanId, scanFolderKnownOf(scanId)]) scanLogFoldersDiscarded.delete(folder);
    scanLogPlaces.delete(scanId);
    scanLogStarts.set(scanId, start);
    scanLogStartsUnderWay.add(start);
  }
  if (start) await scanLogTryToPlace(start);
  const started = scanLogPlaces.get(scanId);
  if (started) await started.log.busy;
}
async function scanLogFlush(scanId) {
  const start = scanLogStarts.get(scanId);
  if (start) await scanLogTryToPlace(start);
  const place = scanLogPlaces.get(scanId);
  if (place) await scanLogWrite(place.log);
}
async function scanLogFlushAll() {
  const starts = [...scanLogStartsUnderWay].map(scanLogTryToPlace),
    writes = [...scanLogs].map(scanLogWrite);
  await Promise.all([...starts, ...writes]);
  if (starts.length) await Promise.all([...scanLogs].map(scanLogWrite));
}
function scanLogEndStart(start) {
  start.isOver = true;
  scanLogStartsUnderWay.delete(start);
  scanLogStopTimer(start);
  if (scanLogStarts.get(start.scanId) === start) scanLogStarts.delete(start.scanId);
}
function scanLogForgetTheFramesOf(id) {
  const firstOfAList = (key) => JSON.parse(key)[0];
  for (const kept of [linesThatSetABox, linesThatSetThePrint])
    for (const key of [...kept.keys()]) if (firstOfAList(key) === id) kept.delete(key);
  for (const key of [...focusProbes.keys()]) if (key.startsWith(id + "/")) focusProbes.delete(key);
}
function scanLogForgetTheScansOf(folder) {
  const isOfTheFolder = (scanId) => scanId === folder || scanFolderKnownOf(scanId) === folder,
    firstOfAList = (key) => JSON.parse(key)[0],
    keptByScan = [
      [scanLogsNotStarted, (scanId) => scanId], [scanNotStartedLastWhy, (scanId) => scanId],
      [scanLogSettings, (scanId) => scanId], [scansWhosePreviewWePosted, (scanId) => scanId],
      [scanLogRepeats, firstOfAList], [linesThatSetABox, firstOfAList], [linesThatSetThePrint, firstOfAList],
      [focusProbes, (key) => key.slice(0, key.lastIndexOf("/"))]];
  for (const [kept, scanIdOf] of keptByScan)
    for (const key of [...kept.keys()]) if (isOfTheFolder(scanIdOf(key))) kept.delete(key);
  for (const known of scanLogTasks.values()) if (isOfTheFolder(known.scanId)) known.scanId = "";
}
async function scanLogDropFolder(folder, dir, { starts, left, drop }) {
  for (const start of starts)
    if (!start.isOver && (await isSameLibrary(start.dir, dir).catch(() => false))) {
      left.push({ scanId: start.scanId, lines: start.lines.waiting, dropped: start.lines.dropped });
      scanLogEndStart(start);
    }
  for (let log = await scanLogFind(dir, folder); log; log = await scanLogFind(dir, folder)) drop(log);
}
async function scanLogDiscard(folder, dir = lib.dir) {
  const discard = { isGivenUp: false },
    dropped = [],
    left = [],
    drop = (log) => {
      for (const [scanId, { log: itsLog, preview }] of scanLogPlaces)
        if (itsLog === log) left.push({ scanId, lines: log.waiting.filter((entry) => entry.preview === preview), dropped: 0 });
      if (left.length) left.at(-1).dropped += log.dropped;
      log.discard = discard;
      dropped.push(log);
      scanLogDrop(log);
    },
    starts = [...scanLogStartsUnderWay].filter(({ scanId }) => scanId === folder || scanFolderKnownOf(scanId) === folder);
  for (const log of [...scanLogs]) if (log.dir === dir && log.folder === folder) drop(log);
  scanLogDiscardsUnderWay++;
  const lookedUp = scanLogStartsInTurn
    .then(() => scanLogDropFolder(folder, dir, { starts, left, drop }))
    .catch(() => {})
    .then(() => {
      scanLogDiscardsUnderWay--;
    });
  scanLogStartsInTurn = lookedUp;
  const over = lookedUp.then(() => Promise.all(dropped.map((log) => log.busy)));
  discard.isGivenUp = !(await scanLogEndsWithin(SCAN_LOG_WAITS_FOR_OTHERS_MOST_MS, over));
  return { discard, left };
}
function scanLogFolderIsGone(folder) {
  scanLogForgetTheScansOf(folder);
  scanLogFoldersDiscarded.add(folder);
}
async function scanLogDiscardAnd(removeTheFolder, folder, dir = lib.dir) {
  const { discard, left } = await scanLogDiscard(folder, dir);
  try {
    await removeTheFolder();
  } catch (e) {
    discard.isGivenUp = false;
    for (const { scanId, lines, dropped } of left) {
      scanLogStart(scanId, false, dir);
      for (const entry of lines) if (!entry.id) scanLogAdd(scanId, entry);
      scanLogCountDropped(scanId, dropped);
    }
    throw e;
  }
  scanLogFolderIsGone(folder);
}
function scanNotDeletedSay(scanId, e, dir, fields = {}) {
  if (isMissingError(e)) return;
  scanLogBehindItsStart({ scanId, scanOrNull: null, dir }, "scan.not_deleted",
    { ...fields, why: (e instanceof DOMException ? e.name + ": " : "") + errText(e) });
}

document.addEventListener("visibilitychange", () => {
  if (document.visibilityState !== "hidden") return;
  dragsOver();
  scanLogFlushAll();
});
addEventListener("pagehide", () => {
  dragsOver();
  scanLogFlushAll();
});
