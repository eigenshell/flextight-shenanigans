// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

function stateCtrls(n) {
  qLate(STALE_STATE_CTRLS);
  const f = frame(n);
  $("fst").className = "tag " + stateOf(f);
  $("fst").textContent = stateOf(f);
  frameCtrls(n);
}
function frameCtrls(n) {
  const f = frame(n),
    s = $("fppi"),
    ps = [...longSidePxByPpi.keys()].sort((a, b) => a - b),
    locked = !f || started(f);
  s.innerHTML = "";
  for (const p of ps) s.append(new Option(p + " ppi", p));
  s.value = String(ppiOf(n));
  s.disabled = locked;
  s.title = "resolution of this frame (" + keyFor("res-") + " / " + keyFor("res+") + ")";
  toggleSet($("fpk"), !!peekOf(n));
  $("fpk").disabled = locked;
  $("fpk").title = "a focus peek before its window (" + keyFor("peek") + ")";
  toggleSet($("ffast"), fastestOf(n));
  $("ffast").disabled = locked;
  $("ffast").title = "scan this frame binned on the sensor: fastest, less Dmax; " +
    "off, the optics concentrate the light on fewer pixels: most Dmax, slower";
  toggleSet($("fdust"), dustOf(n));
  $("fdust").disabled = !f;
  $("fdust").title = "the dust taken off this frame's JPEG, on the GPU, from its DNG once written " +
    "(the DNG stays as scanned); the library's editor shows it before and after";
  toggleSet($("fnr"), nrOn(n));
  $("fnr").disabled = !f;
  $("fnr").title = "the sensor noise taken off this frame's JPEG (luma and colour; the DNG " +
    "stays as scanned); the preview shows it on its own noise at 525 ppi (best at 1:1, " +
    keyFor("zoom") + "), the JPEG at its own resolution";
  dustSay(n);
}
async function frameSet(n, ppi, peek) {
  while (qStale()) await qSync();
  const f = frame(n);
  if (!f || started(f)) return;
  framePpiOverride[n] = ppi;
  framePeekOverride[n] = peek ? 1 : 0;
  scanSave();
  frameCtrls(n);
  await putJob();
}
async function fastestSet(n, on) {
  while (qStale()) await qSync();
  const f = frame(n);
  if (!f || started(f)) return;
  if (on) frameFastestOverride[n] = 1;
  else delete frameFastestOverride[n];
  scanSave();
  frameCtrls(n);
  await putJob();
}
const resStep = (d) => {
  const ps = [...longSidePxByPpi.keys()].sort((a, b) => a - b),
    i = ps.indexOf(ppiOf(sel)) + d;
  if (sel && i >= 0 && i < ps.length) frameSet(sel, ps[i], peekOf(sel));
};
async function pick(n) {
  preDrop();
  const f = frame(n);
  if (!f) return;
  sel = n;
  pickNextSealedFrame = 0;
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
function stepInStripOrder(d) {
  const i = frames.findIndex((f) => f.n === sel) + d;
  if (i >= 0 && i < frames.length) pick(frames[i].n);
}
