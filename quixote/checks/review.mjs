// SPDX-License-Identifier: GPL-2.0-or-later
import { FOLDER, FRAMES, RECORD, SCAN_ID, SPOOLS } from "./film.mjs";

export const NOTE_OF_FRAME_ONE = "copy:" + SCAN_ID + ":1";
const SAVED_WITHIN_MS = 15000;
const IS_AT_REST = `openScanId && openScanId === cur && stripWhoseReviewHandlesItsQueue === cur && frames.length === ${FRAMES} &&
  drawnFrameMarks.length === ${FRAMES} && sel && !calls.size`;

export const theReviewIsAtRest = (page, scanId = SCAN_ID) =>
  page.until(() => page.run("openScanId") === scanId && page.run(IS_AT_REST), "the review of " + scanId + " open and at rest");
export const startScansAtOnce = (page) => void page.run("countdownMs = 10");
export async function openReview(t, { film = null, ...options } = {}) {
  const { server, disk } = film ?? (await t.landed());
  disk.local.skipDevelopment ??= "1";
  const page = await t.page({ server, disk, hash: "#s=" + FOLDER, ...options });
  startScansAtOnce(page);
  await theReviewIsAtRest(page);
  return page;
}
export async function confirmFrame(page, n) {
  await page.run("pick(" + n + ")");
  page.$("ok").click();
  await page.until('/confirmed|queued|scanning|done/.test(stateOf(frame(' + n + ")))", "frame " + n + " confirmed");
}
export const pressRescan = (page) =>
  page.$("jobs").querySelectorAll("button").find((button) => button.textContent === "Rescan").click();
export const frameIsSaved = (page, n) =>
  page.until("framesWithDngInLibrary.includes(" + n + ") && !writersByWindowTask.size && [...stripTasksById.values()].every((j) => j.closed)",
    "frame " + n + " saved", SAVED_WITHIN_MS);
export async function openEditor(page, n, folder = FOLDER) {
  page.go("lib=" + folder);
  await page.until('$("lib") && document.querySelectorAll("#lib figure").length', "the scan in the Library");
  const { number } = frameInTheRecord(page.disk, n, RECORD.replace(FOLDER, folder));
  await page.run('edOpen("' + folder + '.preview1", ' + n + ", " + number + ")");
  await page.until("ed && ed.ready", "frame " + n + " in the editor");
}
export const everythingIsWritten = (page) => page.run("scanFlush().then(() => Promise.all(scanWriteQueues.values()))");
export const frameInTheRecord = (disk, n, record = RECORD) => disk.json(record).frames.find((frame) => frame.n === n);
export function addSecondScan(disk, folder) {
  const copies = [["scans/" + FOLDER + "/", "scans/" + folder + "/"], [SPOOLS, SPOOLS.replace(FOLDER, folder)]];
  for (const [from, to] of copies) for (const path of disk.ls(from)) disk.put(path.replace(from, to), disk.bytes(path));
}
export function hold() {
  let letGo = null;
  const held = new Promise((done) => (letGo = done));
  return { held, letGo };
}
