// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let frames = [],
  dec = {},
  framesWithDngInLibrary = [],
  sel = 0,
  task = null,
  meta = "";
let framePpiOverride = {},
  frameProbeOverride = {},
  frameFastestOverride = {},
  frameHdrOverride = {},
  longSidePxByPpi = new Map();
const ppiOf = (n) => framePpiOverride[n] || (openScan ? openScan.ppi : 0),
  probeOf = (n) => (frameProbeOverride[n] != null ? frameProbeOverride[n] : probeOn() ? 1 : 0),
  fastestOf = (n) => !!frameFastestOverride[n],
  hdrOf = (n) => !!frameHdrOverride[n],
  pxOf = (n) => longSidePxByPpi.get(ppiOf(n)) || 0,
  planSpec = (planned, emptyPlanIsNothing) => ({
    planned,
    some: emptyPlanIsNothing,
    ppi: framePpiOverride,
    scan_ppi: openScan ? openScan.ppi : 0,
    px: [...longSidePxByPpi],
    focus_probe: frameProbeOverride,
    focus_probe_on: probeOn() ? 1 : 0,
    fastest: frameFastestOverride,
    hdr: frameHdrOverride,
  });
let dusts = {};
const dustOf = (n) => !!dusts[n];
const NR_ON = { nr_sensor: 1, nr_chroma: 2, nr_grain: 0, sharpen: 0 },
  NR_OFF = { nr_sensor: 0, nr_chroma: 0, nr_grain: 0, sharpen: 0 };
let nrs = {};
const nrOf = (n) => nrs[n] || NR_ON,
  nrOn = (n) => nrOf(n).nr_sensor > 0,
  sameDetail = (a, b) => !!a && !!b && a.nr_sensor === b.nr_sensor && a.nr_chroma === b.nr_chroma;
let pvOk = 0,
  pvImg = null,
  kk = {},
  turns = {},
  nm = {},
  printEditGenerations = { k: {}, t: {} },
  scanning = new Set(),
  rescan = new Set(),
  zoomed = 0;
let stripBarRubberBand = null,
  splitCutPreviewPx = 0,
  lastFrameTap = null;
let jobBeforePreviewAgain = "";
let stripTasksById = new Map(),
  framesToRetry = new Set(),
  eventStream = null;
let streamedPreview = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 },
  pickNextSealedFrame = 0,
  scanHasPageJob = 0,
  jobWaitsForPreviewEnd = 0;
const NN = (n) => String(n).padStart(2, "0"),
  frame = (n) => frames.find((f) => f.n === n);
const autoName = (n) => cur + "_frame" + NN(n);
const stateOf = (f) => queueTable.state[f.n];
const started = (f) => /queued|scanning|done/.test(stateOf(f));
let queueTable = { key: "", state: {}, todo: [], started: [], bat: "", clear: false, decide: {} },
  queueTableRun = null,
  staleDrawingBits = 0;
const STALE_MARKS = 1,
  STALE_JOBS = 2,
  STALE_STATE_CTRLS = 4;
const qPage = () => ({
    frames: frames.map((f) => f.n),
    dec,
    landed: framesWithDngInLibrary,
    rescan: [...rescan],
    scanning: [...scanning],
    failed: [...framesToRetry],
    tasks: [...stripTasksById.values()].map((j) => ({ id: j.id, kind: j.kind, state: j.state,
                                          closed: !!j.closed, frames: j.frames,
                                          seenEnded: !!j.seenEnded })),
  }),
  qFacts = () => JSON.stringify(qPage()),
  qStale = () => qFacts() !== queueTable.key;
function qSync() {
  return (queueTableRun =
    queueTableRun ||
    (async () => {
      try {
        for (let key = qFacts(); key !== queueTable.key; key = qFacts()) {
          const r = await ft("queue", "table", key);
          if (qFacts() === key) queueTable = Object.assign(r, { key });
        }
      } finally {
        queueTableRun = null;
      }
      const late = staleDrawingBits;
      staleDrawingBits = 0;
      if (late & STALE_MARKS) drawMarks();
      if (late & STALE_JOBS) jobs();
      if (late & STALE_STATE_CTRLS && frame(sel)) stateCtrls(sel);
    })());
}
function qLate(staleBit) {
  if (!qStale()) return;
  staleDrawingBits |= staleBit;
  qSync().catch((e) => st(e.message, 1));
}
async function queueCallUntilInputHolds(call, inputJson, useAnswerAtOnce) {
  for (;;) {
    const a = inputJson(),
      r = await ft("queue", call, a);
    if (inputJson() === a) return useAnswerAtOnce(r);
  }
}
const sortFrames = () => frames.sort((a, b) => a.x - b.x || a.n - b.n);
