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
  const r = n && plannedJobText && !pvOpen() ? await ft("frameEstimate", plannedJobText, n, singlePassIsOn(), openScanId).catch(() => null) : null;
  if (asked !== estAskedLast || n !== sel) return;
  const seconds = r ? r.seconds : null;
  $("fest").textContent = estText(seconds);
  $("fest").classList.toggle("na", seconds == null);
}
async function mayChangeTheScanOf(n, action) {
  await orNotDone(action, QUEUE_NOT_READ, async () => {
    while (qStale()) await qSync();
  });
  if (!action.isOfTheOpenScan()) {
    action.notDone();
    return false;
  }
  const f = frame(n);
  return !!f && !started(f);
}
async function frameSet(n, ppi, probe, topic = "frame.probe") {
  const isResolution = topic === "frame.resolution",
    valueNow = () => ({ from: isResolution ? ppiOf(n) : !!probeOf(n) }),
    setting = actionTaken(topic, { frame: n, ...valueNow(), to: isResolution ? ppi : !!probe });
  if (!(await mayChangeTheScanOf(n, setting))) {
    setting.notDone(valueNow());
    return;
  }
  const line = setting.done(valueNow());
  if (dmaxOff(ppi) && !fastestOf(n) && line)
    scanLog(setting.scanId, "frame.fastest", { frame: n, from: false, to: true, by: setting.by }, [line]);
  framePpiOverride[n] = ppi;
  frameProbeOverride[n] = probe ? 1 : 0;
  if (dmaxOff(ppi)) frameFastestOverride[n] = 1;
  scanSave();
  frameCtrls(n);
  await putJob();
  return true;
}
async function fastestSet(n, on) {
  const setting = actionTaken("frame.fastest", { frame: n, from: fastestOf(n), to: on });
  if (!(await mayChangeTheScanOf(n, setting))) {
    setting.notDone({ from: fastestOf(n) });
    return;
  }
  setting.done({ from: fastestOf(n) });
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
async function pick(n, onPicking = () => {}) {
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
  if (n !== sel) {
    dragsOver();
    sliderForUpAndDownLetGo();
  }
  onPicking();
  sel = n;
  pickNextSealedFrame = 0;
  bigPrint = null;
  for (const id of OFFERED_FOR_A_PICKED_FRAME) $(id).disabled = false;
  $("fno").textContent = n;
  $("ftab").textContent = NN(n);
  $("name").placeholder = autoName(n);
  $("name").value = nm[n] || "";
  keys(n);
  stateCtrls(n);
  drawStrip();
  await redraw();
  prefetch();
}
function keys(n) {
  paperCtrl(n);
  printSlidersShow($("keys"), { cmyd: kOf(n), tone: toneOf(n) },
                   { isBlackAndWhite: filmIsBlackAndWhite(film ? film.emulsion : scanStockId()) }, moveSlider, copyToOtherFrames);
  copyButtonShow($("keys"), copyFacts);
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
  pickAsAsked(frames[frames.findIndex((f) => f.n === sel) + d]);
}
async function pickAsAsked(fOrUndefined) {
  const pickedNow = () => ({ from: sel || undefined }),
    { from } = pickedNow(),
    to = fOrUndefined ? fOrUndefined.n : from,
    picking = actionTaken("frame.picked", { from, to });
  try {
    if (fOrUndefined) await pick(to, () => picking.done(pickedNow()));
  } finally {
    picking.notDone();
  }
}
