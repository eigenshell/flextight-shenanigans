// SPDX-License-Identifier: GPL-2.0-or-later
// The page's output (notes/specs/2026-11-17-one-scan-path-design.md,
// rules 3 and 7): card C, the output folder and the JPEG box, and the
// one writer of #scan.disabled. Every scan writes each frame's DNG into
// a folder this browser picked (File System Access; review.js keeps the
// writer); the JPEG box adds a JPEG of the same size. The box is
// remembered per viewer for new strips (ls "jpeg", off at first); a
// strip keeps its own (strip.scan jpeg = yes|no, POSTed by index.html's
// SCAN). index.html loads this deferred.
"use strict";

// the last pick's failure (a cancel), kept over a re-render until a choice
let quickSaid = "";
// sessionStorage, ss() from index.html: oq "folder" once one is picked
const OUT_Q = "oq";
function outReady() {
  return typeof showDirectoryPicker === "function" && ss(OUT_Q) === "folder";
}
// the only writer of #scan.disabled (output spec 9, plan Decision 12)
function outGate() {
  const b = document.getElementById("scan");
  if (b) b.disabled = !outReady();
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
// a session change (claim, takeover): re-gate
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
    '<div class="row" id="oq-row"><b>Output folder</b>' +
    '<span class="note" id="oq-say"></span>' +
    '<button id="oq-choose">Choose…</button></div>' +
    '<label class="note"><input type="checkbox" id="oq-jpeg"> Also write a JPEG' +
    ' <small>same size as the DNG</small></label>';
  host.append(s);
  document.getElementById("oq-choose").onclick = outQuickPick;
  const j = document.getElementById("oq-jpeg");
  j.checked = ls("jpeg") === "1";
  j.onchange = () => ls("jpeg", j.checked ? "1" : "0");
}

outPanel();
outRefresh();
