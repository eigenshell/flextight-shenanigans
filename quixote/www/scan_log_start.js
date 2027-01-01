// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const SCAN_LOG_UNREADABLE = "unknown";
const SCAN_LOG_VALUE_COMES_WITHIN_MS = 5000;
const scanLogValueOrUnknown = (value) => value ?? SCAN_LOG_UNREADABLE;
const scanLogValuesKnownNow = (values) =>
  Object.fromEntries(Object.entries(values).map(([name, value]) =>
    [name, scanLogValueOrUnknown(value instanceof Promise ? null : value)]));
async function scanLogValueRead(value) {
  if (!(value instanceof Promise)) return value;
  let stopWaiting;
  const tooLate = new Promise((resolve) => (stopWaiting = clockAfter(SCAN_LOG_VALUE_COMES_WITHIN_MS, () => resolve(null)))),
    read = await Promise.race([value.catch(() => null), tooLate]);
  stopWaiting();
  return read;
}
const scanLogValuesRead = async (values) =>
  Object.fromEntries(await Promise.all(Object.entries(values).map(async ([name, value]) =>
    [name, scanLogValueOrUnknown(await scanLogValueRead(value))])));

function scanLogPageValues() {
  const server = api("/api/status"),
    gpu = ft("gpuState");
  return {
    page: libftVersion || ft("version"),
    scan_server: server.then((s) => s.version),
    scanner_id: server.then((s) => s.scanner_id),
    browser: navigator.userAgent,
    system: navigator.userAgentData?.platform,
    memory_gb: navigator.deviceMemory,
    gpu: gpu.then((g) => g.adapter),
    can_develop: gpu.then((g) => g.canDevelop),
    can_develop_why: gpu.then((g) => g.why),
    time_zone: Intl.DateTimeFormat().resolvedOptions().timeZone,
    in_control: ctl(),
  };
}
function scanLogScanValues(scanId, scanOrNull, dir) {
  const place = libPlace(scanId, dir),
    record = scanOrNull ? null : scanRead(scanId, dir).then((read) => read.scan),
    ofTheScan = (valueOf) => (scanOrNull ? valueOf(scanOrNull) : record.then(valueOf));
  return {
    scan: place.then((p) => p.folder),
    preview: place.then((p) => p.preview),
    library: dir.name,
    holder: ofTheScan((scan) => scan.holder?.choice),
    film: ofTheScan((scan) => scan.emulsion),
    paper: ofTheScan((scan) => scan.paper || ""),
    ppi: ofTheScan((scan) => scan.ppi),
    jpeg: ofTheScan((scan) => scan.jpeg),
    first_frame: ofTheScan((scan) => scan.first_frame),
    numbers: ofTheScan((scan) => Object.fromEntries(scan.frames.filter((f) => f.number !== null).map((f) => [f.n, f.number]))),
    probe_focus: probeOn(),
    skip_development: skipDevelopment(),
    microcode: mcLastStatusOrNull,
  };
}

async function scanLogStartLine(scanId, topic, values) {
  const line = scanLog(scanId, topic, scanLogValuesKnownNow(values)),
    read = await scanLogValuesRead(values),
    isWrittenAlready = !!line.id;
  if (!isWrittenAlready) line.fields = scanLogFieldsCopied(read);
  else if (scanLogLatest(scanId, topic)) scanLog(scanId, topic, read);
  return JSON.stringify(read);
}
const scanLogSettings = new Map();
async function scanLogStartBlock(scanId, scanOrNull = null, dir = lib.dir) {
  if (!dir) return;
  const page = scanLogStartLine(scanId, "start.page", scanLogPageValues()),
    written = scanLogStartLine(scanId, "start.scan", scanLogScanValues(scanId, scanOrNull, dir));
  scanLogSettings.set(scanId, { dir, written });
  await Promise.all([page, written]);
}
function scanLogBehindItsStart({ scanId, scanOrNull, dir }, topic, fields) {
  const settings = scanLogSettings.get(scanId),
    hasALog = scanLogPlaces.has(scanId) || scanLogStarts.has(scanId),
    isStartedByThisPage = hasALog && !!settings && settings.dir === dir;
  if (!isStartedByThisPage) {
    scanLogStart(scanId, false, dir);
    scanLogStartBlock(scanId, scanOrNull, dir);
  }
  scanLog(scanId, topic, fields);
}
function scanLogSettingChanged(scanId) {
  const settings = scanLogSettings.get(scanId);
  if (!settings) return Promise.resolve();
  settings.written = settings.written.then(async (before) => {
    const scanOrNull = openScanId === scanId ? openScan : null,
      read = await scanLogValuesRead(scanLogScanValues(scanId, scanOrNull, settings.dir)),
      now = JSON.stringify(read);
    if (now !== before && scanLogLatest(scanId, "start.scan")) scanLog(scanId, "start.scan", read);
    return now;
  });
  return settings.written;
}

let scanWhoseLogStartedWithIt = "";
function scanLogStartOnOpening(scanId, scan, dir) {
  const isStartedAlready = scanWhoseLogStartedWithIt === scanId;
  scanWhoseLogStartedWithIt = "";
  if (isStartedAlready) return;
  scanLogStart(scanId, false, dir);
  scanLogStartBlock(scanId, scan, dir);
}
