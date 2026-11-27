// SPDX-License-Identifier: GPL-2.0-or-later
// Card C, the library (notes/specs/2026-11-24-library-folder-design.md;
// library.js reads and writes it): the folder's name and state, Choose…
// (the browser's folder picker), "Create library here" (a folder that is
// not a library yet: an explicit click, never on its own), "Allow access"
// (Chrome asks again in each session), and the JPEG box; and the one
// writer of #scan.disabled: SCAN only with an open library this page may
// write. Every scan writes each frame's DNG into the library (review.js
// keeps the writer: scans/<id>/raw/NN.dng); the JPEG box adds a JPEG of
// the same size and its thumb (out/NN.jpg, out/thumbs/NN.jpg). The box is
// remembered per viewer for new scans (ls "jpeg", off at first); a scan
// keeps its own (scan.json jpeg, made by index.html's SCAN). index.html
// loads this deferred, after library.js.
"use strict";

// the last click's outcome (a cancel, a failure), said until the next click
let outSaid = "",
  outBad = false;
// SCAN's gate: an open library this page may write
function outReady() {
  return typeof showDirectoryPicker === "function" && libWritable();
}
// the only writer of #scan.disabled (output spec 9, plan Decision 12)
function outGate() {
  const b = document.getElementById("scan");
  if (b) b.disabled = !outReady();
}
// card C's words and buttons for the library as it is now
function outShow() {
  const say = document.getElementById("oq-say");
  if (!say) return;
  const pick = document.getElementById("oq-choose"),
    make = document.getElementById("oq-create"),
    allow = document.getElementById("oq-allow"),
    n = lib.dir ? lib.dir.name : "";
  let m = "",
    bad = false;
  pick.hidden = false;
  make.hidden = true;
  allow.hidden = true;
  if (typeof showDirectoryPicker !== "function") {
    // iOS and Firefox: no folder picker, no library
    pick.hidden = true;
    m = LIB_NO_API;
    bad = true;
  } else if (!lib.dir) {
    m = lib.why || "no library chosen: Choose… a folder (an empty one becomes a new library)";
    bad = !!lib.why;
  } else if (lib.perm === "prompt") {
    allow.hidden = false;
    m = n + ": the browser asks again in each session: Allow access to read and write it";
  } else if (lib.perm === "denied") {
    allow.hidden = false;
    m = n + ": the browser refused access: Allow access, or Choose… another folder";
    bad = true;
  } else if (!lib.state) {
    m = n + ": " + (lib.why || "not opened");
    bad = true;
  } else
    switch (lib.state) {
      case "library":
        m = "library: " + n;
        break;
      case "not-a-library":
        make.hidden = false;
        m = n + " is not a library yet (" + lib.why + "): Create library here makes one";
        break;
      case "newer":
        m = n + ": " + lib.why + ": read only, nothing is written (update this page)";
        bad = true;
        break;
      case "broken":
        m = n + ": " + lib.why + ": nothing is written or repaired";
        bad = true;
        break;
    }
  say.textContent = m + (outSaid ? " · " + outSaid : "");
  say.classList.toggle("err", bad || outBad);
}
// the rows as they are now (library.json read again; libRefresh redraws
// them and gates SCAN)
async function outRefresh() {
  await libBooted;
  await libRefresh();
}
// a session change (claim, takeover): re-gate
function outSession() {
  outRefresh();
}
// a click on one of card C's buttons: its outcome said, the rows redrawn
async function outClick(f) {
  outSaid = "";
  outBad = false;
  try {
    await f();
  } catch (e) {
    const cancel = e.message === "cancelled";
    outSaid = cancel ? "choosing cancelled: nothing changed" : libErr(e);
    outBad = !cancel;
  }
  outShow();
  outGate();
  // the landing's recent scans (review.js) from the library as it is now
  if (typeof recentShow === "function") recentShow().catch(() => {});
}
function outPanel() {
  const host = document.getElementById("output");
  if (!host || document.getElementById("outrows")) return;
  const s = document.createElement("div");
  s.id = "outrows";
  s.innerHTML =
    '<div class="row" id="oq-row"><b>Folder</b>' +
    '<span class="note" id="oq-say"></span>' +
    '<button id="oq-choose">Choose…</button>' +
    '<button id="oq-create" hidden>Create library here</button>' +
    '<button id="oq-allow" hidden>Allow access</button></div>' +
    '<label class="note"><input type="checkbox" id="oq-jpeg"> Also write a JPEG' +
    ' <small>same size as the DNG</small></label>';
  host.append(s);
  document.getElementById("oq-choose").onclick = () => outClick(libPick);
  document.getElementById("oq-create").onclick = () => outClick(libCreate);
  document.getElementById("oq-allow").onclick = () => outClick(() => libPermission(true));
  const j = document.getElementById("oq-jpeg");
  j.checked = ls("jpeg") === "1";
  j.onchange = () => ls("jpeg", j.checked ? "1" : "0");
}

outPanel();
libBooted.then(() => {
  outShow();
  outGate();
});
