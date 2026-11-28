// SPDX-License-Identifier: GPL-2.0-or-later
// Card C, the library (notes/specs/2026-11-24-library-folder-design.md;
// library.js reads and writes it): the folder's name and state, Choose…
// (the browser's folder picker), "Create library here" (a folder that is
// not a library yet: an explicit click, never on its own), "Allow access"
// (Chrome asks once more after a restart, unless allowed on every
// visit), and the JPEG box; and the one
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
// the words for a library that is remembered and needs a click: after
// a restart Chrome asks once more (its "Allow on every visit" keeps it
// allowed from then on). viewer.js says the same
const OUT_ASK = "remembered: the browser asks once more after a restart: Allow access " +
  "(Chrome: \u201cAllow on every visit\u201d keeps it allowed)";
// card C's folder, words and buttons for the library as it is now: the
// folder's name in its own box (the browser tells a page a folder's
// name, never where it is on the disk), what it is under it
function outShow() {
  const say = document.getElementById("oq-say");
  if (!say) return;
  const path = document.getElementById("oq-path"),
    pick = document.getElementById("oq-choose"),
    make = document.getElementById("oq-create"),
    allow = document.getElementById("oq-allow");
  let m = "",
    bad = false;
  pick.hidden = false;
  pick.textContent = lib.dir ? "Choose another\u2026" : "Choose\u2026";
  make.hidden = true;
  allow.hidden = true;
  path.textContent = lib.dir ? lib.dir.name : "no folder chosen";
  path.classList.toggle("none", !lib.dir);
  if (typeof showDirectoryPicker !== "function") {
    // iOS and Firefox: no folder picker, no library
    pick.hidden = true;
    m = LIB_NO_API;
    bad = true;
  } else if (!lib.dir) {
    m = lib.why || "no library chosen: Choose\u2026 a folder (an empty one becomes a new library)";
    bad = !!lib.why;
  } else if (lib.perm === "prompt") {
    allow.hidden = false;
    m = OUT_ASK;
  } else if (lib.perm === "denied") {
    allow.hidden = false;
    m = "the browser refused access: Allow access, or Choose another\u2026 folder";
    bad = true;
  } else if (!lib.state) {
    m = lib.why || "not opened";
    bad = true;
  } else
    switch (lib.state) {
      case "library":
        m = "library open: read and write allowed";
        break;
      case "not-a-library":
        make.hidden = false;
        m = "not a library yet (" + lib.why + "): Create library here makes one";
        break;
      case "newer":
        m = lib.why + ": read only, nothing is written (update this page)";
        bad = true;
        break;
      case "broken":
        m = lib.why + ": nothing is written or repaired";
        bad = true;
        break;
    }
  say.textContent = m + (outSaid ? " \u00b7 " + outSaid : "");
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
    '<div id="oq-path" title="the browser tells a page the folder\'s name only, never where it is"></div>' +
    '<p class="note" id="oq-say"></p>' +
    '<div class="row"><button id="oq-allow" hidden>Allow access</button>' +
    '<button id="oq-choose">Choose\u2026</button>' +
    '<button id="oq-create" hidden>Create library here</button></div>' +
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
