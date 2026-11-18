// SPDX-License-Identifier: GPL-2.0-or-later
// The page's output (notes/specs/2026-11-17-one-scan-path-design.md,
// rule 7): the two output rows (only the selected scan type's row shows)
// and the one writer of #scan.disabled. A quick scan writes to a folder
// this browser picked (File System Access; review.js keeps the writer);
// an archive scan's DNGs go to the scanner's --archive folder.
// index.html loads this deferred; archive.js keeps the archive mode.
"use strict";

// the last pick's failure (a cancel), kept over a re-render until a choice
let quickSaid = "";
// sessionStorage, ss() from index.html: oq "folder" once one is picked
const OUT_Q = "oq";
function isArchiveMode() {
  return typeof arcOn !== "undefined" && arcOn;
}
function outReady() {
  if (isArchiveMode()) return true;
  return typeof showDirectoryPicker === "function" && ss(OUT_Q) === "folder";
}
// the only writer of #scan.disabled (output spec 9, plan Decision 12); it
// shows the selected mode's row, so a mode change re-gates and re-shows
function outGate() {
  const b = document.getElementById("scan");
  if (!b) return;
  const arch = isArchiveMode();
  const q = document.getElementById("oq-row"), a = document.getElementById("oa-row");
  if (q) q.hidden = arch;
  if (a) a.hidden = !arch;
  b.disabled = (arch && !arcFilm) || !outReady();
}
async function outQuickShow() {
  const say = document.getElementById("oq-say"),
    btn = document.getElementById("oq-choose");
  if (!say) return;
  say.classList.remove("err");
  if (typeof showDirectoryPicker !== "function") {
    // iOS and Firefox: no folder picker, no output
    btn.hidden = true;
    ss(OUT_Q, "");
    say.textContent = "this browser has no folder write API: use Chrome, Edge, or Chrome on Android";
    say.classList.add("err");
    return;
  }
  btn.hidden = false;
  const name = ss(OUT_Q) === "folder" ? await outputFolderName() : "";
  say.textContent = ss(OUT_Q) === "folder"
    ? (name ? "folder: " + name : "folder: choose it again in Output")
    : quickSaid || "no folder chosen";   // a missing handle stays chosen: the write says so
  say.classList.toggle("err", ss(OUT_Q) !== "folder" && !!quickSaid &&
                              quickSaid !== "output folder: cancelled");
}
// the rows as they are now, and SCAN gated
async function outRefresh() {
  await outQuickShow();
  outGate();
}
// a session change (claim, takeover, detach/attach): re-gate
function outSession() {
  outRefresh();
}
async function outQuickPick() {
  const say = document.getElementById("oq-say");
  try {
    if (typeof showDirectoryPicker !== "function")
      throw new Error("this browser has no folder write API");
    await chooseOutputFolder();
    ss(OUT_Q, "folder");
    quickSaid = "";
    say.classList.remove("err");
  } catch (e) {
    quickSaid = e.message;
    say.textContent = e.message;          // a cancel changes nothing
    say.classList.toggle("err", e.message !== "output folder: cancelled");
    return;
  }
  await outRefresh();
}
function outPanel() {
  const host = document.getElementById("output");
  if (!host || document.getElementById("outrows")) return;
  const s = document.createElement("div");
  s.id = "outrows";
  s.innerHTML =
    '<div class="row" id="oq-row"><b>Quick scan output</b>' +
    '<span class="note" id="oq-say"></span>' +
    '<button id="oq-choose">Choose…</button></div>' +
    '<div class="row" id="oa-row" hidden><b>Archive output</b>' +
    '<span class="note" id="oa-say">the scanner\'s archive folder</span></div>';
  host.append(s);
  document.getElementById("oq-choose").onclick = outQuickPick;
}

outPanel();
outRefresh();
