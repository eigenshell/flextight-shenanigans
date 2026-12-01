// SPDX-License-Identifier: GPL-2.0-or-later
// What the page holds about the open scan's frames: the frames, their
// decisions and per-frame settings, the queue's tasks, the streamed
// preview; each frame's state word.
// A part of the review screen: review.js lists the parts.
"use strict";

let frames = [],
  dec = {},
  // the frames whose DNG is in the library (this page's writer, or the
  // scan's frames[].raw: scanLanded)
  landed = [],
  sel = 0,
  task = null,
  meta = "";
// each frame's own resolution (ppi) and focus peek (0/1), the scan's
// frames[].ppi and .peek (one-scan-path rule 4); a frame without them
// takes the scan's ppi and the landing's peek switch. resPx: ppi -> px
// on a frame's long side (the engine's resolutions), the plan's sizes
let fppi = {},
  fpeek = {},
  resPx = new Map();
const ppiOf = (n) => fppi[n] || (scan ? scan.ppi : 0),
  peekOf = (n) => (fpeek[n] != null ? fpeek[n] : peekOn() ? 1 : 0),
  pxOf = (n) => resPx.get(ppiOf(n)) || 0,
  // what the engine plans the frames from (ftw_plan_frames: pxOf and
  // peekOf of each frame in strip order): the frames planned, some: 1
  // when none planned is nothing to plan
  planSpec = (planned, some) => ({
    frames: frames.map((f) => f.n),
    planned,
    some,
    ppi: fppi,
    scan_ppi: scan ? scan.ppi : 0,
    px: [...resPx],
    peek: fpeek,
    peek_on: peekOn() ? 1 : 0,
  });
// each frame's dust removal (dust.js), the scan's frames[].dust: off
// unless set; any time, before or after the frame is written
let dusts = {};
const dustOf = (n) => !!dusts[n];
// each frame's noise reduction (its JPEG's; libft ft_look_detail), the
// scan's frames[].detail: ft_share_detail unless set; off: nr_sensor 0.
// Any time, before or after the frame is written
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
  gen = { k: {}, t: {} },
  scanning = new Set(),
  rescan = new Set(),
  zoomed = 0;
// the strip bar's drag: a rubber band on empty film (a click picks instead)
let lvDrag = null,
  // where a split would cut, preview px along the strip (0: none)
  cutAt = 0,
  // the last tap on a frame (touch has no hover): {n, x}, strip px
  tapAt = null;
// a re-detect under way: the scan's job before "Preview again"
let redetect = "";
// this strip's tasks in the scanner's queue (one per window, the preview
// one too), by id: {id, kind, op, name, state, srv, frames, reason, crops,
// closed, rescan, body, keys, dof, sharp, more}; state is the page's
// (a preview stays running until its last line is fed), srv the box's;
// frames whose task ended without them (to retry: never sent again by
// themselves); es: the one event stream
let tk = new Map(),
  failed = new Set(),
  es = null;
// the streamed preview: raw lines not yet fed, begun, the holder grid
// used, its data (td, stream.js) and part (p); waiting: every frame decided, the
// next sealed frame is picked; jobPut: the scan's job is the page's
let sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 },
  waiting = 0,
  jobPut = 0,
  jobDirty = 0;
const NN = (n) => String(n).padStart(2, "0"),
  frame = (n) => frames.find((f) => f.n === n);
const autoName = (n) => cur + "_frame" + NN(n);
// every frame scans at the strip's ppi (share planning prices them all on a
// 36 mm long side), so a partial, half or user frame is an ordinary frame
// (the engine's qx_queue.c: "table", read from qt)
const stateOf = (f) => qt.state[f.n];
const started = (f) => /queued|scanning|done/.test(stateOf(f));
// the queue table (qx_queue.c "table"): every frame's state, the frames
// to queue, the numbers started, the queue said and each decision's
// outcome, from the page's facts (qFacts). Read synchronously (drawMarks
// draws every frame's state at every draw); made again once per change
// (qSync, a worker away). key: the facts it was made from. qtLate: drawn
// from a table gone stale (qLate's bits): drawn again once fresh.
// What must not read a stale one first waits:
// while (qStale()) await qSync();
let qt = { key: "", state: {}, todo: [], started: [], bat: "", clear: false, decide: {} },
  qtRun = null,
  qtLate = 0;
const qPage = () => ({
    frames: frames.map((f) => f.n),
    dec,
    landed,
    rescan: [...rescan],
    scanning: [...scanning],
    failed: [...failed],
    tasks: [...tk.values()].map((j) => ({ id: j.id, kind: j.kind, state: j.state,
                                          closed: !!j.closed, frames: j.frames,
                                          seenEnded: !!j.seenEnded })),
  }),
  qFacts = () => JSON.stringify(qPage()),
  qStale = () => qFacts() !== qt.key;
function qSync() {
  return (qtRun =
    qtRun ||
    (async () => {
      try {
        for (let key = qFacts(); key !== qt.key; key = qFacts()) {
          const r = await ft("queue", "table", key);
          if (qFacts() === key) qt = Object.assign(r, { key });
        }
      } finally {
        qtRun = null;
      }
      const late = qtLate;
      qtLate = 0;
      if (late & 1) drawMarks();
      if (late & 2) jobs();
      if (late & 4 && frame(sel)) stateCtrls(sel);
    })());
}
// a drawing (bit: 1 drawMarks, 2 jobs, 4 stateCtrls) made from qt: when
// it is stale, made fresh and the drawing done again
function qLate(bit) {
  if (!qStale()) return;
  qtLate |= bit;
  qSync().catch((e) => st(e.message, 1));
}
// an engine call (qx_queue.c) on the page's state as it stands: input()
// (its JSON) read again after the call (anything may change meanwhile)
// and the call made again until it held; then use(answer) at once,
// before anything else can change it
async function onNow(call, input, use) {
  for (;;) {
    const a = input(),
      r = await ft("queue", call, a);
    if (input() === a) return use(r);
  }
}
// the page's frames in strip order: the engine's job order, so the sizes
// putJob and planFor send positionally land on the right frames
const sortFrames = () => frames.sort((a, b) => a.x - b.x || a.n - b.n);
