// SPDX-License-Identifier: GPL-2.0-or-later
// The frame panel: one frame picked, its controls and C/M/Y/D keys.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// the selected frame's state (a frame written changes it)
function stateCtrls(n) {
  const f = frame(n);
  $("fst").className = "tag " + stateOf(f);
  $("fst").textContent = stateOf(f);
  frameCtrls(n);
}
// the frame's resolution and peek (one-scan-path rule 4): set while
// composing; fixed once the frame is queued, scanning or done
function frameCtrls(n) {
  const f = frame(n),
    s = $("fppi"),
    ps = [...resPx.keys()].sort((a, b) => a - b),
    locked = !f || started(f);
  s.innerHTML = "";
  for (const p of ps) s.append(new Option(p + " ppi", p));
  s.value = String(ppiOf(n));
  s.disabled = locked;
  s.title = "resolution of this frame (" + keyFor("res-") + " / " + keyFor("res+") + ")";
  $("fpk").checked = !!peekOf(n);
  $("fpk").disabled = locked;
  $("fpk").title = "a focus peek before its window (" + keyFor("peek") + ")";
  // dust removal: never locked (a frame written gets its JPEG again)
  $("fdust").checked = dustOf(n);
  $("fdust").disabled = !f;
  $("fdust").title = "the dust taken off this frame's JPEG, on the GPU, from its DNG once written " +
    "(the DNG stays as scanned); the library's editor shows it before and after";
  // noise reduction: never locked either (a frame written gets its JPEG
  // again)
  $("fnr").checked = nrOn(n);
  $("fnr").disabled = !f;
  $("fnr").title = "the sensor noise taken off this frame's JPEG (luma and colour; the DNG " +
    "stays as scanned): seen at 1:1 in the JPEG";
  dustSay(n);
}
// a frame's settings changed: kept (the scan's frames[].ppi and .peek),
// the plan again (the scan's job)
async function frameSet(n, ppi, peek) {
  const f = frame(n);
  if (!f || started(f)) return;
  fppi[n] = ppi;
  fpeek[n] = peek ? 1 : 0;
  scanSave();
  frameCtrls(n);
  await putJob();
}
const resStep = (d) => {
  const ps = [...resPx.keys()].sort((a, b) => a - b),
    i = ps.indexOf(ppiOf(sel)) + d;
  if (sel && i >= 0 && i < ps.length) frameSet(sel, ps[i], peekOf(sel));
};
// one frame selected: its controls from the page's maps, then its print
async function pick(n) {
  preDrop();
  const f = frame(n);
  if (!f) return;
  sel = n;
  waiting = 0;
  bigPrint = null;
  $("fno").textContent = n;
  $("ftab").textContent = NN(n);
  $("name").placeholder = autoName(n);
  $("name").value = nm[n] || "";
  keys(kOf(n));
  stateCtrls(n);
  drawStrip();
  await redraw();
  prefetch();
}
function keys(k) {
  $("keys").innerHTML = "";
  "CMYD".split("").forEach((c, i) => {
    const s = document.createElement("div");
    s.className = "k";
    s.innerHTML =
      "<i>" +
      c +
      "</i><b>" +
      (k[i] > 0 ? "+" : "") +
      k[i] +
      "</b><span><kbd>" +
      keyFor(c.toLowerCase() + "+") +
      "</kbd><kbd>" +
      keyFor(c.toLowerCase() + "-") +
      '</kbd></span><button aria-label="' +
      c +
      ' minus">−</button><button aria-label="' +
      c +
      ' plus">+</button>';
    const b = s.querySelectorAll("button");
    b[0].onclick = () => click(i, -1);
    b[1].onclick = () => click(i, 1);
    $("keys").append(s);
  });
  for (const [id, a] of [
    ["prev", "prev"],
    ["skip", "skip"],
    ["ok", "confirm"],
    ["next", "next"],
    ["sp", "split-here"],
    ["mg", "merge-next"],
    ["un", "undo-edit"],
    ["rd", "redo-edit"],
  ])
    $(id).querySelector("kbd").textContent = keyFor(a);
}
// the arrows step in strip order (the frames array's order), not by number
function step(d) {
  const i = frames.findIndex((f) => f.n === sel) + d;
  if (i >= 0 && i < frames.length) pick(frames[i].n);
}
