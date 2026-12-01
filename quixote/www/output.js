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
// the library as the engine reads it (qx_library_view.c): card C's
// words and buttons, the viewer's words (viewer.js) -> a promise of
// {card, viewer}. Taken from lib (and the last click's outcome) at the
// call
function outWords() {
  return ft("libraryWords", { api: typeof showDirectoryPicker === "function",
                              dir: lib.dir ? lib.dir.name : null, perm: lib.perm, state: lib.state,
                              why: lib.why, said: outSaid, said_bad: outBad });
}
// card C's folder, words and buttons for the library as it is now: the
// folder's name in its own box (the browser tells a page a folder's
// name, never where it is on the disk), what it is under it. -> a
// promise, once drawn (calls draw in call order: the engine answers in
// order)
async function outShow() {
  if (!document.getElementById("oq-say")) return;
  const c = (await outWords()).card,
    say = document.getElementById("oq-say"),
    path = document.getElementById("oq-path"),
    pick = document.getElementById("oq-choose");
  pick.hidden = c.pick_hidden;
  pick.textContent = c.pick_label;
  document.getElementById("oq-create").hidden = c.make_hidden;
  document.getElementById("oq-allow").hidden = c.allow_hidden;
  path.textContent = c.path;
  path.classList.toggle("none", c.path_none);
  say.textContent = c.text;
  say.classList.toggle("err", c.bad);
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
  outGate();
  await outShow();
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
  outGate();
  return outShow();
});
