// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const SCAN_LOG_REPEATS_COUNTED_EVERY_MS = 1000;
const ENGINE_CALL_IS_SLOW_AFTER_MS = 500;

const hasWorkUnderWay = (scanId) =>
  lastQ.tasks.some((task) => task.strip === scanId && !ended(task.state)) ||
  [...writersByWindowTask.values()].some((writer) => writer.s === scanId) ||
  [...workUnderWay.values()].some((work) => work.scanId === scanId) ||
  (openScanId === scanId && !!(scanDue || scanWriting));
const openScanIdWhileAtWork = () => (openScanId && hasWorkUnderWay(openScanId) ? openScanId : "");
function scanIdOfTheReview() {
  if (!ctl()) return "";
  if (startingScan && idBeingStarted) return idBeingStarted;
  if (isReviewOnTheScreen()) return scanIdBeingClosed || cur;
  const isAReviewOpening = location.hash.startsWith("#s=");
  return (isAReviewOpening && idBeingStarted) || openScanIdWhileAtWork();
}
const scanIdsOnTheScreen = () => [...new Set([ed ? ed.id : "", scanIdOfTheReview()])].filter(Boolean);

const scanLogRepeats = new Map();
function scanLogCountTheRepeats(key, scanId, topic) {
  const repeat = { times: 0, fields: null };
  scanLogRepeats.set(key, repeat);
  clockAfter(SCAN_LOG_REPEATS_COUNTED_EVERY_MS, () => {
    const { times, fields } = repeat,
      isForgotten = scanLogRepeats.get(key) !== repeat,
      isLogKept = !!scanLogLatest(scanId, topic);
    if (isForgotten) return;
    if (!times || !isLogKept) {
      scanLogRepeats.delete(key);
      return;
    }
    scanLog(scanId, topic, { ...fields, times });
    scanLogCountTheRepeats(key, scanId, topic);
  });
}
function scanLogOnceASecond(scanId, topic, whatRepeats, fields, entryOrNull = null) {
  const key = JSON.stringify([scanId, topic, whatRepeats]),
    repeat = scanLogRepeats.get(key);
  if (repeat) {
    const isSlowerSeen = !!repeat.fields && repeat.fields.ms > fields.ms;
    repeat.times++;
    if (!isSlowerSeen) repeat.fields = fields;
    return;
  }
  if (entryOrNull) scanLogAdd(scanId, entryOrNull);
  else scanLog(scanId, topic, fields);
  scanLogCountTheRepeats(key, scanId, topic);
}
function withoutAnErrorOfItsOwn(run) {
  try {
    return run();
  } catch {
    return undefined;
  }
}

function scanLogOnTheScreen(topic, whatRepeats, fields) {
  for (const scanId of scanIdsOnTheScreen()) scanLogOnceASecond(scanId, topic, whatRepeats, fields);
}

const isWorthALine = (said) => said.trim() !== "" && !said.trimEnd().endsWith("%");
function scanLogMessage(source, text, scanIdOrUndefined, errorOrIsBad) {
  withoutAnErrorOfItsOwn(() => {
    const said = String(text ?? "");
    if (!isWorthALine(said)) return;
    const isErrorGiven = errorOrIsBad instanceof Error,
      error = isErrorGiven ? errorNotIn(said, errorOrIsBad) : takeTheErrorBehind(said),
      line = ["message", [source, said, error], { source, text: said, error }];
    const scanId = scanIdOrUndefined ?? scanIdOfTheReview();
    if (scanId !== NO_SCAN_LOG) scanLogOnceASecond(scanId, ...line);
  });
}

const SCANNER_LINES_HELD_MOST = 1000;
const NOT_SAID_YET = null,
  NOT_SAID_BY_AN_EARLIER_STREAM = "earlier";
let bootOfTheStream = NOT_SAID_YET,
  lastBootSaid = NOT_SAID_YET,
  timesTheStreamOpened = 0,
  scannerLinesHeld = [],
  scannerLinesLetGo = [];
const scanIdOfTheTask = ({ boot, taskId }) =>
  lastQ.boot === boot ? lastQ.tasks.find((task) => task.id === taskId)?.strip : undefined;
function scannerLineLetGo({ boot, taskId }) {
  const known = scannerLinesLetGo.find((letGo) => letGo.boot === boot && letGo.taskId === taskId);
  if (known) known.count++;
  else scannerLinesLetGo.push({ boot, taskId, count: 1 });
}
function scannerLinesLetGoAll() {
  scannerLinesHeld.forEach(scannerLineLetGo);
  scannerLinesHeld = [];
}
function scannerLineHold(line) {
  if (scannerLinesHeld.length < SCANNER_LINES_HELD_MOST) scannerLinesHeld.push(line);
  else scannerLineLetGo(line);
}
function scanLogScannerLine(text, taskId) {
  withoutAnErrorOfItsOwn(() => {
    if ((taskId && !ctl()) || !isWorthALine(text)) return;
    const meaning = scannerLineMeaning(text, taskId);
    if (!meaning) return;
    const { topic, fields } = meaning;
    if (!taskId) {
      scanLogOnTheScreen(topic, fields, fields);
      return;
    }
    const line = { boot: bootOfTheStream, taskId, topic, fields, entry: scanLogEntry(topic, fields, []) },
      scanId = scanIdOfTheTask(line);
    if (scanId) scannerLineWrite(scanId, line);
    else scannerLineHold(line);
  });
}
function scannerLineWrite(scanId, { boot, taskId, topic, fields, entry }) {
  if (topic === "scanner.line") scanLogOnceASecond(scanId, topic, fields, fields, entry);
  else if (isTenthReachedFirst(scanLogTaskOf(boot, taskId).tenthsByStep, fields)) scanLogAdd(scanId, entry);
}
function scannerLinesOfListedTasksWrite() {
  withoutAnErrorOfItsOwn(() => {
    if (!ctl()) return;
    const isOfAnEndedBoot = ({ boot }) => lastQ.boot === bootOfTheStream && boot !== bootOfTheStream,
      notListed = (lines, write) => lines.filter((line) => {
        const scanId = scanIdOfTheTask(line);
        if (scanId) write(scanId, line);
        return !scanId && !isOfAnEndedBoot(line);
      });
    scannerLinesHeld = notListed(scannerLinesHeld, scannerLineWrite);
    scannerLinesLetGo = notListed(scannerLinesLetGo, (scanId, { count }) => scanLogCountDropped(scanId, count));
  });
}
function scannerLinesTakeTheirBoot(before, boot) {
  for (const line of [...scannerLinesHeld, ...scannerLinesLetGo]) if (line.boot === before) line.boot = boot;
}
function scannerStreamOpened() {
  timesTheStreamOpened++;
  tenthsOfTheStreamByTask.clear();
  bootOfTheStream = NOT_SAID_YET;
  scannerLinesTakeTheirBoot(NOT_SAID_YET, NOT_SAID_BY_AN_EARLIER_STREAM);
}
async function scannerStreamAskItsBoot(stream) {
  const opening = timesTheStreamOpened,
    queue = await api("/api/tasks").catch(() => null),
    isStillOpen = opening === timesTheStreamOpened && stream.readyState === EventSource.OPEN;
  if (queue && isStillOpen && bootOfTheStream === NOT_SAID_YET) scannerStreamSaysItsBoot(queue.boot);
}
function scannerStreamSaysItsBoot(boot) {
  if (bootOfTheStream === boot) return;
  const isSameBootAllAlong = lastBootSaid === boot;
  bootOfTheStream = lastBootSaid = boot;
  scannerLinesTakeTheirBoot(NOT_SAID_YET, boot);
  if (isSameBootAllAlong) scannerLinesTakeTheirBoot(NOT_SAID_BY_AN_EARLIER_STREAM, boot);
  scannerLinesOfListedTasksWrite();
}
function scanLogRequestFailed(method, path, status, why) {
  withoutAnErrorOfItsOwn(() => {
    const fields = { method, path: String(path).split("?")[0], status, why };
    scanLogOnTheScreen("request.failed", fields, fields);
  });
}
function scanLogPageError(where, text, stack) {
  withoutAnErrorOfItsOwn(() =>
    scanLogOnTheScreen("page.error", [where, text], { text, where, stack }));
}
const stackOf = (error) => (error && error.stack) || undefined;
const placeOf = (event) => event.filename + ":" + event.lineno + ":" + event.colno;
addEventListener("error", (event) => {
  const { error } = event;
  scanLogPageError("error", error ? scanLogTextOf(error) : event.message, stackOf(error) || placeOf(event));
});
addEventListener("unhandledrejection", ({ reason }) =>
  scanLogPageError("unhandledrejection", scanLogTextOf(reason), stackOf(reason)));
W.onerror = (event) => scanLogPageError("engine worker", event.message, placeOf(event));

const askTheEngine = ft.t;
function logIfSlow(op, askedAt, waiting) {
  withoutAnErrorOfItsOwn(() => {
    const ms = Math.round(performance.now() - askedAt);
    if (ms > ENGINE_CALL_IS_SLOW_AFTER_MS && !ENGINE_CALLS_ABOUT_LOGS.has(op))
      scanLogOnTheScreen("engine.slow", op, { op, ms, waiting });
  });
}
function scanIdOfTheEngineCall(op) {
  if (/^(look|editor)/.test(op)) return ed ? ed.id : NO_SCAN_LOG;
  if (/^render/.test(op)) return vw.renderingFrameKey.split("/")[0];
  return undefined;
}
ft.t = (op, transfer, ...input) => {
  const askedAt = performance.now(),
    waiting = calls.size,
    answer = askTheEngine(op, transfer, ...input),
    call = calls.get(cid),
    [resolve, reject] = call;
  engineCallIsAbout(scanIdOfTheEngineCall(op), answer);
  call[0] = (result) => {
    logIfSlow(op, askedAt, waiting);
    resolve(result);
  };
  call[1] = (error) => {
    logIfSlow(op, askedAt, waiting);
    reject(error);
  };
  return answer;
};
