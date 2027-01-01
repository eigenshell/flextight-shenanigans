// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let frames = [],
  dec = {},
  framesWithDngInLibrary = [],
  sel = 0,
  task = null,
  meta = "";
let framePpiOverride = {},
  frameFastestOverride = {},
  longSidePxByPpi = new Map(),
  dmaxSaidByPpi = new Map();
const ppiOf = (n) => framePpiOverride[n] || (openScan ? openScan.ppi : 0),
  fastestOf = (n) => !!frameFastestOverride[n],
  pxOf = (n) => longSidePxByPpi.get(ppiOf(n)) || 0,
  planSpec = (planned, emptyPlanIsNothing, decision) => ({
    planned,
    some: emptyPlanIsNothing,
    decision,
    ppi: framePpiOverride,
    scan_ppi: openScan ? openScan.ppi : 0,
    px: [...longSidePxByPpi],
    focus_probe_on: probeOn() ? 1 : 0,
    fastest: frameFastestOverride,
  });
let dusts = {};
const dustOf = (n) => dusts[n] !== false;
let NR_ON = null,
  NR_OFF = null,
  PRINT_RESET = null;
const printRule = (call, facts) => ft("printRules", call, JSON.stringify(facts));
Promise.all([printRule("detail", { on: true }), printRule("detail", { on: false }), printRule("reset", {})])
  .then(([on, off, reset]) => ([NR_ON, NR_OFF, PRINT_RESET] = [on, off, reset]))
  .catch((e) => st(textForUser(e, "the print settings could not load: reload the page"), 1));
let nrs = {};
const nrOf = (n) => nrs[n] || NR_ON,
  nrOn = (n) => nrOf(n).nr_sensor > 0,
  sameDetail = (a, b) => !!a && !!b && a.nr_sensor === b.nr_sensor && a.nr_chroma === b.nr_chroma;
const noPrintEdits = () => ({ k: {}, tone: {}, t: {}, paper: {} });
let pvOk = 0,
  pvImg = null,
  kk = {},
  tones = {},
  turns = {},
  framePapers = {},
  nm = {},
  printEditGenerations = noPrintEdits(),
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
const NN = (label) => String(label).padStart(2, "0"),
  frame = (n) => frames.find((f) => f.n === n);
const recordedFrames = (scanOrNull = openScan) => (scanOrNull ? scanOrNull.frames : []),
  frameNumber = (n, scanOrNull = openScan) => (recordedFrames(scanOrNull).find((f) => f.n === n) || { number: n }).number,
  frameLabel = (n) => frameNumber(n),
  frameSaid = (n) => "frame " + frameLabel(n),
  frameLabels = () => Object.fromEntries([...frames, ...recordedFrames()].map(({ n }) => [n, frameLabel(n)]));
let autoNames = { key: "", names: new Map() },
  autoNamesRun = null;
const autoNamesKey = () => JSON.stringify([cur, frames.map((f) => [f.n, frameLabel(f.n)])]);
function autoNamesLate() {
  if (autoNamesRun || autoNames.key === autoNamesKey()) return;
  autoNamesRun = (async () => {
    try {
      for (let key = autoNamesKey(); key !== autoNames.key; key = autoNamesKey()) {
        const numbers = frames.map((f) => f.n),
          r = await printRule("names", { strip: (await libPlace(cur)).folder, frames: numbers.map(frameLabel) });
        if (autoNamesKey() === key) autoNames = { key, names: new Map(numbers.map((n, i) => [n, r.auto[i]])) };
      }
    } finally {
      autoNamesRun = null;
    }
    jobs();
    if (frame(sel)) $("name").placeholder = autoName(sel);
  })().catch((e) => st(textForUser(e, "the frames' names could not be made"), 1));
}
const autoName = (n) => {
  autoNamesLate();
  return autoNames.names.get(n) || "";
};
const stateOf = (f) => queueTable.state[f.n];
const started = (f) => /queued|scanning|done/.test(stateOf(f));
let queueTable = {
    key: "",
    state: {},
    todo: [],
    started: [],
    job_left: "",
    clear: false,
    decide: {},
    button: {},
    retry: [],
    may_preview_again: false,
  },
  queueTableRun = null,
  staleDrawingBits = 0;
const STALE_MARKS = 1,
  STALE_JOBS = 2,
  STALE_STATE_CTRLS = 4;
const qPage = () => ({
    frames: frames.map((f) => f.n),
    labels: frameLabels(),
    dec,
    landed: framesWithDngInLibrary,
    rescan: [...rescan],
    scanning: [...scanning],
    failed: [...framesToRetry],
    tasks: [...stripTasksById.values()].map((j) => ({ id: j.id, kind: j.kind, state: j.state,
                                          closed: !!j.closed, frames: j.frames,
                                          seenEnded: !!j.seenEnded })),
  }),
  recordedFramesBeyondTheDecisions = () =>
    (openScan ? openScan.frames : [])
      .filter((f) => f.raw || f.failed || dec[f.n] === undefined)
      .map((f) => ({ n: f.n, decision: f.decision, raw: !!f.raw, failed: !!f.failed })),
  qFacts = () => JSON.stringify({ ...qPage(), record: recordedFramesBeyondTheDecisions() }),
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
const QUEUE_NOT_READ = "the scan queue could not be read: reload the page";
function qLate(staleBit) {
  if (!qStale()) return;
  staleDrawingBits |= staleBit;
  qSync().catch((e) => st(textForUser(e, QUEUE_NOT_READ), 1));
}
async function queueCallUntilInputHolds(call, inputJson, useAnswerAtOnce) {
  for (;;) {
    const a = inputJson(),
      r = await ft("queue", call, a);
    if (inputJson() === a) return useAnswerAtOnce(r);
  }
}
const sortFrames = () => frames.sort((a, b) => a.x - b.x || a.n - b.n);
