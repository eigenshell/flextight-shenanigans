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
    locked = !f || started(f);
  framePpiCtrl(n, locked);
  toggleSet($("fprobe"), !!probeOf(n));
  $("fprobe").disabled = locked;
  $("fprobe").title = "a focus probe before its window (" + keyFor("probe-focus") + ")";
  toggleSet($("ffast"), fastestOf(n));
  toggleSet($("fdmax"), !fastestOf(n));
  $("ffast").disabled = locked;
  $("fdmax").disabled = locked || dmaxOff(ppiOf(n));
  $("ffast").title = "fastest, a little less shadow detail";
  $("fdmax").title = "most shadow detail, slower";
  toggleSet($("fdust"), dustOf(n));
  $("fdust").disabled = !f;
  $("fdust").title = "removes dust from this frame's JPEG; the raw scan stays as it is. " +
    "The library's editor shows before and after";
  toggleSet($("fnr"), nrOn(n));
  $("fnr").disabled = !f;
  $("fnr").title = "removes noise from this frame's JPEG; the raw scan stays as it is. " +
    "See it best at 1:1 (" + keyFor("zoom") + ")";
  dustSay(n);
  estSay(n);
}
const estText = (seconds) => {
  if (seconds == null) return "—";
  const s = Math.round(seconds);
  return s < 60 ? s + " s" : Math.floor(s / 60) + " m " + String(s % 60).padStart(2, "0") + " s";
};
let estAskedLast = 0;
function estRedo() {
  if (sel) estSay(sel);
}
async function estSay(n) {
  if (n !== sel) return;
  const asked = ++estAskedLast;
  $("fest").textContent = "";
  $("fest").classList.remove("na");
  const plannedJobText = openScan && openScan.job;
  const r = n && plannedJobText && !pvOpen() ? await ft("frameEstimate", plannedJobText, n).catch(() => null) : null;
  if (asked !== estAskedLast || n !== sel) return;
  const seconds = r ? r.seconds : null;
  $("fest").textContent = estText(seconds);
  $("fest").classList.toggle("na", seconds == null);
}
async function frameSet(n, ppi, probe) {
  while (qStale()) await qSync();
  const f = frame(n);
  if (!f || started(f)) return;
  framePpiOverride[n] = ppi;
  frameProbeOverride[n] = probe ? 1 : 0;
  if (dmaxOff(ppi)) frameFastestOverride[n] = 1;
  scanSave();
  frameCtrls(n);
  await putJob();
  return true;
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
const OFFERED_FOR_A_PICKED_FRAME = ["name", "tl", "tr", "zm", "prev", "skip", "ok", "next"],
  SET_PER_FRAME = ["ffast", "fdmax", "fprobe", "fdust", "fnr"];
function panelEmpty() {
  for (const id of ["fno", "ftab"]) $(id).textContent = "—";
  for (const id of ["fst", "keys", "fppi"]) $(id).replaceChildren();
  $("name").value = $("name").placeholder = "";
  for (const id of SET_PER_FRAME) toggleSet($(id), false);
  for (const id of [...OFFERED_FOR_A_PICKED_FRAME, ...SET_PER_FRAME, "fppi"]) $(id).disabled = true;
  dustSay(0);
  estSay(0);
}
async function pick(n) {
  preDrop();
  const f = frame(n),
    scan = openScan;
  if (f && dmaxOff(ppiOf(n))) {
    while (qStale()) await qSync();
    if (!started(f)) {
      frameFastestOverride[n] = 1;
      scanSave();
    }
  }
  if (!f || openScan !== scan || !frame(n)) return;
  sel = n;
  pickNextSealedFrame = 0;
  bigPrint = null;
  for (const id of OFFERED_FOR_A_PICKED_FRAME) $(id).disabled = false;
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
