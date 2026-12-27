// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const FOCUS_CROPS_WAITING_MOST_BYTES = 128 * 1024 * 1024,
  FOCUS_CROP_LINES_A_CALL = 8,
  FOCUS_CROP_BYTES_PER_PIXEL = 6,
  FOCUS_ANSWER_LOOKED_FOR_EVERY_MS = 200,
  FOCUS_CROP_NAME = /^([\d-]+)_(\d{3,})_-?\d+\.dng$/,
  FOCUS_CROPS_SCORED = "focusCropsScored";
const focusCropsInThisPagesCare = new Set();
let focusCropsWaiting = [],
  focusCropUnderWay = null,
  focusCropBeingWritten = Promise.resolve();

const focusCropKey = ({ scanId, boot, task, part }) => [scanId, boot, task, part].join("/");
function focusCropsScored() {
  try {
    return JSON.parse(ss(FOCUS_CROPS_SCORED) || "[]");
  } catch {
    return [];
  }
}
function focusCropScored(scanId, j, part, offset) {
  const crop = { scanId, boot: lastQ.boot || 0, task: j.id, name: j.name, frames: j.frames, part, offset };
  focusCropsInThisPagesCare.add(focusCropKey(crop));
  ss(FOCUS_CROPS_SCORED, JSON.stringify([...focusCropsScored(), crop]));
  return crop;
}
function focusCropSettled(crop) {
  const key = focusCropKey(crop);
  ss(FOCUS_CROPS_SCORED, JSON.stringify(focusCropsScored().filter((scored) => focusCropKey(scored) !== key)));
}
const isAQueueKnown = () => lastQ.boot !== undefined,
  isTheTaskOfTheCropOpen = ({ boot, task }) => boot === (lastQ.boot || 0) &&
    lastQ.tasks.some((t) => t.id === task && !ended(t.state));
function focusCropsStillScored(crops) {
  const scored = new Set(focusCropsScored().map(focusCropKey));
  return crops.filter((crop) => scored.has(focusCropKey(crop)));
}
function focusCropsTakenIntoCare(scanId, isWanted) {
  const crops = focusCropsScored().filter((crop) =>
    crop.scanId === scanId && !focusCropsInThisPagesCare.has(focusCropKey(crop)) && isWanted(crop));
  for (const crop of crops) focusCropsInThisPagesCare.add(focusCropKey(crop));
  return crops;
}
function focusCropsScoredBeforeAReloadKeep() {
  if (!cur || !ctl() || stripWhoseReviewHandlesItsQueue !== cur || !isAQueueKnown()) return;
  const crops = focusCropsTakenIntoCare(cur, () => true),
    tdOf = (crop) => {
      const j = isTheTaskOfTheCropOpen(crop) && stripTasksById.get(crop.task);
      return j && !j.closed ? pull(j) : null;
    },
    streamed = crops.filter(tdOf);
  for (const crop of streamed) focusCropFromItsStreamKeep(crop, tdOf(crop));
  focusCropsFromTheBrowserKeep(crops.filter((crop) => !streamed.includes(crop)));
}
async function focusCropFromItsStreamKeep(crop, td) {
  const part = await td.part(crop.part);
  if (part || (crop.scanId === cur && ctl())) return focusCropReadKeep(crop, part, td.browserError || td.why);
  focusCropsInThisPagesCare.delete(focusCropKey(crop));
}
async function focusCropsFromTheBrowserKeep(crops) {
  for (const key of new Set(crops.map(({ boot, task }) => taskKey(boot, task)))) {
    await noFocusAnswerIsDue();
    const ofTheTask = focusCropsStillScored(crops.filter(({ boot, task }) => taskKey(boot, task) === key));
    if (!ofTheTask.length) continue;
    const { scanId, name, task, boot } = ofTheTask[0];
    try {
      const td = await SD.readStoredCrops({ strip: scanId, name, id: task, boot, parts: ofTheTask.map((crop) => crop.part) },
        FOCUS_CROPS_WAITING_MOST_BYTES - focusCropsBytes(focusCropsHeld()));
      for (const crop of ofTheTask) focusCropReadKeep(crop, await td.part(crop.part), td.why);
    } catch (e) {
      for (const crop of focusCropsStillScored(ofTheTask)) focusCropNotKept(crop, "its scan data could not be read: " + e.name + ": " + errText(e));
    }
  }
}
function focusCropReadKeep(crop, part, whyNot) {
  if (!focusCropsStillScored([crop]).length) return;
  if (part && part.cal()) focusCropKeep(crop, part, focusProbeOf(crop.scanId, crop.task).crops.get(crop.part));
  else if (whyNot === SD_MISSING) focusCropNotKept(crop, "its scan data was no longer in this browser");
  else focusCropNotKept(crop, "crop " + crop.part + " was not whole in its scan data" +
    (whyNot && whyNot !== SD_TORN ? ": " + whyNot : ""));
}

const focusCropsHeld = () => (focusCropUnderWay ? [focusCropUnderWay, ...focusCropsWaiting] : focusCropsWaiting);
const focusCropsBytes = (crops) =>
  [...new Set(crops.flatMap(({ raw, cal }) => [raw, cal]))].reduce((sum, bytes) => sum + bytes.length, 0);
function focusCropNotKept(crop, why) {
  const { scanId, frames, offset, file, cropLine } = crop;
  focusCropSettled(crop);
  scanLog(scanId, "focus.crop_not_kept", { frames, offset, file, why }, [cropLine]);
}
function focusCropKeep(scored, part, cropLine) {
  const { scanId } = scored,
    dir = (openScan && openScanId === scanId && libraryByScan.get(openScan)) || lib.dir,
    crop = {
      ...scored, cropLine, dir, folder: libPlace(scanId, dir).then((place) => place.folder), isGone: false,
      raw: part.raw, cal: part.cal(), faul: part.faul, head: part.head, px: Number(part.kv.px),
      clock: localClock(),
    },
    held = focusCropsHeld(),
    heldBytes = focusCropsBytes(held),
    moreBytes = focusCropsBytes([...held, crop]) - heldBytes;
  markRejectionHandledLater(crop.folder);
  if (heldBytes + moreBytes > FOCUS_CROPS_WAITING_MOST_BYTES)
    return focusCropNotKept(crop, "crops of " + heldBytes + " bytes wait to be written: " + moreBytes +
      " more would pass the limit of " + FOCUS_CROPS_WAITING_MOST_BYTES);
  focusCropsWaiting.push(crop);
  focusCropsGoOn();
}
function focusCropsGoOn() {
  if (focusCropUnderWay || !focusCropsWaiting.length) return;
  const crop = (focusCropUnderWay = focusCropsWaiting.shift());
  focusCropWrite(crop)
    .catch((e) => {
      if (!crop.isGone) focusCropNotKept(crop, (e instanceof DOMException ? e.name + ": " : "") + errText(e));
    })
    .then(() => {
      focusCropUnderWay = null;
      focusCropsGoOn();
    });
}

const mayAProbeNotYetReadWait = () => ctl() && (!isAQueueKnown() ||
    lastQ.tasks.some((t) => t.strip === cur && t.kind === "scan" && /^(running|waiting)$/.test(t.state) && !stripTasksById.has(t.id))),
  isAFocusAnswerDue = () => mayAProbeNotYetReadWait() ||
    [...stripTasksById.values()].some((j) => !j.closed && !j.answered && !j.nopeak &&
      /^(running|waiting)$/.test(j.srv) && j.body && j.body.focus.sweep);
async function noFocusAnswerIsDue() {
  while (isAFocusAnswerDue()) await new Promise((resolve) => clockAfter(FOCUS_ANSWER_LOOKED_FOR_EVERY_MS, resolve));
}
const focusCropHeader = (head, lines) =>
  head.split("\n").filter((line) => line && !/^\s*lines\s*=/.test(line)).concat("lines=" + lines, "").join("\n");
async function focusCropDng({ scanId, raw, cal, faul, head, px, clock }, description) {
  const lineBytes = px * FOCUS_CROP_BYTES_PER_PIXEL,
    chunkBytes = FOCUS_CROP_LINES_A_CALL * lineBytes,
    header = focusCropHeader(head, raw.length / lineBytes),
    { date } = await ft("dngText", {}, clock);
  await noFocusAnswerIsDue();
  const begun = await ft("dngBegin", 0, cal, header, faul, description, date),
    parts = [begun.head];
  let handle = begun.handle;
  try {
    for (let at = 0; at < raw.length; at += chunkBytes) {
      await noFocusAnswerIsDue();
      const chunk = raw.slice(at, at + chunkBytes),
        [made] = (await ft.t("feed", [chunk.buffer], [handle], [], chunk)).dng;
      if (made.err) throw engineRefusal("feed", made.err, undefined, scanId);
      parts.push(made.bytes);
    }
    const ending = handle;
    handle = 0;
    await ft("dngEnd", ending);
  } finally {
    if (handle) await ft("dngAbort", handle).catch(() => {});
  }
  return new Blob(parts);
}
async function focusHighestCropKept({ folder, dir }, framesText) {
  let highest = 0;
  try {
    const focus = await (await libFolder(await folder, dir)).getDirectoryHandle("focus");
    for await (const name of focus.keys()) {
      const [, frames, number] = FOCUS_CROP_NAME.exec(name) || [];
      if (frames === framesText) highest = Math.max(highest, Number(number));
    }
  } catch (e) {
    if (e.name !== "NotFoundError") throw e;
  }
  return highest;
}
async function focusCropWrite(crop) {
  const { scanId, frames, offset, cropLine } = crop,
    framesText = frames.map(NN).join("-"),
    number = 1 + (await focusHighestCropKept(crop, framesText)),
    name = framesText + "_" + String(number).padStart(3, "0") + "_" + offset + ".dng",
    file = (crop.file = "focus/" + name),
    dng = await focusCropDng(crop, "focus crop " + number + " of " + what(crop) + " at " + offset);
  if (crop.isGone) return;
  focusCropBeingWritten = focusCropPut(crop, name, dng);
  if (!(await focusCropBeingWritten)) return;
  crop.sayKept = () => {
    focusCropSettled(crop);
    scanLog(scanId, "focus.crop_kept", { frames, crop: number, file }, [cropLine]);
  };
  if (!crop.isGone) crop.sayKept();
}
async function focusCropPut(crop, name, dng) {
  const focus = await (await libFolder(await crop.folder, crop.dir)).getDirectoryHandle("focus", { create: true });
  if (await folderHas(focus, name)) throw new Error("a file of this name is there already");
  if (crop.isGone) return false;
  try {
    await libWrite(focus, name, dng);
  } catch (e) {
    await libRemoveOnceUnlocked(focus, name).catch(() => {});
    throw e;
  }
  return true;
}
async function focusCropsDiscard(folder, dir = lib.dir, onlyOfScanOrNull = null) {
  const discarded = { scored: [], waiting: [] },
    isOfTheScan = ({ scanId }) => !onlyOfScanOrNull || scanId === onlyOfScanOrNull;
  for (const crop of focusCropsScored().filter(isOfTheScan))
    if ((await libPlace(crop.scanId, dir)).folder === folder) {
      discarded.scored.push(crop);
      focusCropSettled(crop);
    }
  for (const crop of focusCropsHeld().filter(isOfTheScan))
    if ((await isSameLibrary(crop.dir, dir)) && (await crop.folder.catch(() => "")) === folder) crop.isGone = true;
  discarded.waiting = focusCropsHeld().filter((crop) => crop.isGone);
  focusCropsWaiting = focusCropsWaiting.filter((crop) => !crop.isGone);
  await focusCropBeingWritten.catch(() => {});
  return discarded;
}
function focusCropsKeepAfterAll({ scored, waiting }) {
  ss(FOCUS_CROPS_SCORED, JSON.stringify([...focusCropsScored(), ...scored]));
  for (const crop of waiting) crop.isGone = false;
  for (const crop of waiting)
    if (crop.sayKept) crop.sayKept();
    else if (crop !== focusCropUnderWay) focusCropsWaiting.push(crop);
  focusCropsGoOn();
}
