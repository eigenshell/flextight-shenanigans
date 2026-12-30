// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const SINGLE_PASS_SETTING = "singlePassScanning";

function singlePassIsOn() {
  try {
    return localStorage.getItem(SINGLE_PASS_SETTING) === "1";
  } catch {
    return false;
  }
}

function singlePassKeep(on) {
  try {
    if (on) localStorage.setItem(SINGLE_PASS_SETTING, "1");
    else localStorage.removeItem(SINGLE_PASS_SETTING);
  } catch {
    logSay("setup", "localStorage unavailable: setting not kept");
  }
}

function singlePassSettingBuild() {
  const section = document.createElement("section");
  section.innerHTML =
    '<h2>Experimental features</h2><button class="tog" id="single-pass" aria-pressed="false">' +
    "Single-pass multi-frame scanning</button>";
  $("settings").append(section);
  toggleSet($("single-pass"), singlePassIsOn());
  toggleWire($("single-pass"), singlePassKeep);
}

const calibrationsKeptKey = (boot) => "calibrationsKept:" + boot;
function singlePassNamesTheCalibrationsKept(body) {
  const first = Number(ss(calibrationsKeptKey(lastQ.boot)));
  if (body.single_pass && first) body.calibration = first;
}
function singlePassTaskSent(id, body) {
  const key = calibrationsKeptKey(lastQ.boot);
  if (body.single_pass && !ss(key)) ss(key, String(id));
}

const awaitsTheFilmShift = () =>
  [...stripTasksById.values()].some(
    (j) => !j.closed && j.body && j.body.single_pass && !j.isFilmShiftKnown,
  );

const isScannedInASinglePass = (j) =>
  j.kind !== "preview" && (j.body ? !!j.body.single_pass : singlePassIsOn());
const isASinglePassOpen = () =>
  [...stripTasksById.values()].some((j) => !j.closed && isScannedInASinglePass(j));
function leaveTheFramesNotQueuedToRetry() {
  for (const { n } of frames) {
    const isToBeScanned = dec[n] === "confirmed" && (!framesWithDngInLibrary.includes(n) || rescan.has(n));
    if (isToBeScanned && !jobOf(n)) framesToRetry.add(n);
  }
  jobs();
  drawMarks();
}
function stopTheFramesAfter(stopped) {
  leaveTheFramesNotQueuedToRetry();
  queueChangesInTurn = queueChangesInTurn
    .then(async () => {
      const { boot } = lastQ,
        after = [...stripTasksById.values()].filter((j) => j !== stopped && !j.closed && j.kind !== "preview");
      for (const j of after) {
        const { was } = await api("/api/tasks/" + j.id, { method: "DELETE" });
        if (was !== "dropped" || j.state !== "queued") continue;
        taskRemovalAnswered(boot, j.id, { was });
        stripTasksById.delete(j.id);
      }
      leaveTheFramesNotQueuedToRetry();
      if (after.length) await queueFollow(await api("/api/tasks"));
    })
    .catch((e) => st(e.message, 1));
}

document.addEventListener("DOMContentLoaded", singlePassSettingBuild);
