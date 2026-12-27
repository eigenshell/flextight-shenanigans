// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const TASKS_OF_REPLACED_PREVIEWS = "tasksOfReplacedPreviews";
function tasksOfReplacedPreviews() {
  try {
    return JSON.parse(ls(TASKS_OF_REPLACED_PREVIEWS) || "[]");
  } catch {
    return [];
  }
}
const isOfAReplacedPreview = ({ boot, id }) => tasksOfReplacedPreviews().includes(taskKey(boot, id));
async function tasksOfTheEmptyPreviewForget({ id, tasks }, boot) {
  const ledgerOrNull = await api("/api/ledger").catch(() => null),
    keys = (records) => records.map((record) => taskKey(record.boot, record.id)),
    mayStillBeRead = new Set(keys(ledgerOrNull || [])),
    ofThePreview = ledgerOrNull ? keys(await ledgerRecordsOf(id, ledgerOrNull)) : [],
    kept = tasksOfReplacedPreviews().filter((key) => !ledgerOrNull || mayStillBeRead.has(key));
  ls(TASKS_OF_REPLACED_PREVIEWS, JSON.stringify([...new Set([...kept, ...ofThePreview, ...tasks.map((task) => taskKey(boot, task))])]));
}

function isThePageStillAtWorkOn(id) {
  return !!cancelCountdown || writersByWindowTask.size > 0 || framesWithDngInLibrary.length > 0 ||
    [...workUnderWay.values()].some((work) => work.scanId === id);
}
async function emptyPreviewLook() {
  const id = openScanId,
    { dir } = lib,
    opened = openScan;
  if (!id || !ctl() || !(await isOpenFromThisLibrary(id)) || isThePageStillAtWorkOn(id)) return null;
  await scanFlush();
  const { tasks, boot } = await api("/api/tasks");
  const place = await libPlace(id),
    read = await scanReadAfterItsWrites(id);
  if (read.state !== "ok" || read.scan.created !== opened.created) return null;
  await SD.list(id, true);
  const saved = await whatIsSavedOf({ ...place, scan: read.scan });
  if (saved.hasStoredFrames || whyThePreviewIsNotSaved(saved, { tasks, boot })) return null;
  const names = [...(await libTree(await libFolder(place.folder))).keys()],
    look = await libRule("empty", { id, record: place.record, first_frame: await libFirstFrame(id),
                                    scan: read.scan, names, tasks });
  return look.empty && openScanId === id && !isThePageStillAtWorkOn(id)
    ? { ...place, ...look, dir, boot, frames: read.scan.frames.map((f) => f.n) }
    : null;
}
async function emptyPreviewLeftOrNull() {
  const id = openScanId;
  try {
    return await emptyPreviewLook();
  } catch (e) {
    logSay("library", "whether the preview left is empty could not be read: " + libErr(e), id || NO_SCAN_LOG);
    return null;
  }
}

function sessionKeysOfTheScanForget(id) {
  const start = "t:" + id + ":";
  for (const key of Object.keys(sessionStorage)) if (key.startsWith(start)) sessionStorage.removeItem(key);
}
const unlessMissing = (removal) =>
  removal.catch((e) => {
    if (e.name !== "NotFoundError") throw e;
  });
async function emptyPreviewFilesRemove({ folder, own, dir }, recordOrNull) {
  const scanFolder = await libFolder(folder, dir);
  for (const path of [...own, recordOrNull].filter(Boolean)) {
    const parts = path.split("/"),
      parent = parts.length > 1 ? await scanFolder.getDirectoryHandle(parts[0]) : scanFolder;
    await unlessMissing(libRemoveOnceUnlocked(parent, parts.at(-1)));
  }
}
async function emptyPreviewFolderRemove({ id, folder, own, record, dir }) {
  const crops = await focusCropsDiscard(folder, dir);
  try {
    await scanLogDiscardAnd(async () =>
      libRemoveFolder(await dir.getDirectoryHandle("scans"), folder, [record, ...own]), folder, dir);
  } catch (e) {
    focusCropsKeepAfterAll(crops);
    throw e;
  }
  forgetToUndecide(id);
}
async function emptyPreviewInTheBrowserRemove(emptied) {
  const { id, boot } = emptied;
  await tasksOfTheEmptyPreviewForget(emptied, boot);
  await unlessMissing(SD.removeStrip(id));
  sessionKeysOfTheScanForget(id);
}
async function emptyPreviewTasksRemove({ id, tasks }) {
  for (const task of tasks)
    if ((await api("/api/tasks")).tasks.some((t) => t.id === task && t.strip === id))
      await api("/api/tasks/" + task, { method: "DELETE" });
}
async function emptyPreviewRemove(emptied, replacedByOrNull) {
  const { id, folder, preview, record, frames, dir, alone } = emptied,
    isRecordReplaced = !!replacedByOrNull && replacedByOrNull.id === id,
    steps = [() => emptyPreviewInTheBrowserRemove(emptied), () => emptyPreviewTasksRemove(emptied)];
  if (alone && !replacedByOrNull) steps.push(() => emptyPreviewFolderRemove(emptied));
  else
    steps.push(async () => {
      await focusCropsDiscard(folder, dir, id);
      await emptyPreviewFilesRemove(emptied, isRecordReplaced ? null : record);
      if (!isRecordReplaced) forgetToUndecide(id);
      scanLogForgetTheFramesOf(id);
      scanLog(replacedByOrNull ? replacedByOrNull.id : id, "preview.deleted", { preview, frames });
    });
  let said = "";
  for (const step of steps)
    try {
      await step();
    } catch (e) {
      scanNotDeletedSay(replacedByOrNull ? replacedByOrNull.id : id, e, dir, { file: record });
      said = said || "the empty preview " + preview + " of " + folder + " could not be removed: " + libErr(e);
    }
  return said;
}
