// SPDX-License-Identifier: GPL-2.0-or-later
// The review screen (index.html loads it deferred): the live preview bar
// and the strip's frames as the preview arrives (the engine's streaming
// detector seals each frame once the gap after it shows: it can be judged
// at once and is locked from then on), one at a time (a positive of each, its name,
// crop, turn and C/M/Y/D, confirm or skip), the job list (confirmed frames
// go to the box's batch a moment after the last decision; a crop on a
// frame already scanned asks for a rescan), the prints as frames land,
// the folder writes and the keymaps (qwerty, dvorak). Shares index.html's globals ($, ft, api, get, cur,
// ...). Numbers and pixels come from the engine (ftweb.js); this is glue.
"use strict";

// ------------------------------------------- index.html's, not first paint
// (index.html is the first packet: what only the review and later actions
// use lives here; this file runs before DOMContentLoaded, so before route)
// a call to both: W's answer; WS's on the side (a stripPrint may hold it).
// A lane that fails or answers otherwise is given W's again: strip.print
// (repeated while calls to both go out meanwhile), else the call itself
let bn = 0;
const same = (x, y) =>
  x.status === y.status &&
  JSON.stringify(x.value ?? String(x.reason)) ===
    JSON.stringify(y.value ?? String(y.reason));
async function relane(op, a, x) {
  try {
    if (!/^(lens|planLoad)$/.test(op)) {
      eg++;
      for (let n = -1; n !== bn; ) {
        n = bn;
        const t = await wpost(W, "printText", [], []).catch(() => null);
        if (t == null) return;
        await wpost(WS, "printLoad", [], [t]);
      }
    } else if (x.status === "fulfilled") await wpost(WS, op, [], a);
    else st(op + ": the strip lane took it, the frames lane did not", 1);
  } catch (e) {
    st(op + ": " + e.message, 1);
  } finally {
    eg++;
  }
}
const both = (op, a) => {
  bn++;
  const p = wpost(W, op, [], a);
  Promise.allSettled([p, wpost(WS, op, [], a)]).then(
    ([x, y]) => same(x, y) || relane(op, a, x),
  );
  return p;
};
async function get(p, bin) {
  const r = await fetch(p, { headers: H() });
  if (!r.ok) return null;
  return bin ? new Uint8Array(await r.arrayBuffer()) : r.text();
}
const S = (f) => "/api/strips/" + cur + "/" + f;
// the focus peek switch (spec 2026-11-16, rule 2) under the resolution
// picker: off by default, remembered per viewer (ls catches a refusing
// storage: then off)
const peekOn = () => ls("peek") === "1";
// the live edge check's marks on this strip (preview lines along) and
// the strips whose scans joined its history (edgeFollow)
const edgeMarks = [],
  edgeStrips = new Set();
{
  const l = document.createElement("label");
  l.className = "note";
  l.innerHTML =
    '<input type="checkbox" id="peek"> Focus peek before scan <small>(recommended at higher ppi)</small>';
  $("res").after(l);
  $("peek").checked = peekOn();
  $("peek").onchange = () => ls("peek", $("peek").checked ? "1" : "0");
}
const filmOf = (id) =>
  (ems.find((e) => e.id === id) || {}).mode === "slide" ? "slide" : "neg";
$("tko").onclick = async () => {
  if (
    !confirm(
      "Take over the scanner? The other device's job ends (its finished scans stay).",
    )
  )
    return;
  const r = await claim(1);
  if (r !== true) return st("take over: " + r, 1);
  booted = null;
  watchQ();
  route();
};
// released when the page goes (refused while a job runs: a reload claims it again)
addEventListener("pagehide", () => {
  if (ctl())
    fetch("/api/session", {
      method: "DELETE",
      headers: H(),
      keepalive: true,
    });
});
// a frame's state's colour: its box on the strip bar and its word beside
// the large view (pending: the ink)
const SC = {
  pending: "#f4f1ea",
  confirmed: "#ffd100",
  queued: "#5b95ff",
  scanning: "#ff8a00",
  done: "#35d46f",
  retry: "#ff3b30",
  skipped: "#8f8f8f",
};
// the image beds' fill (index.html's --bed)
const BED = "#161616";
const CSS = `#rv .bar{background:var(--bed);border:var(--b);border-block:12px solid var(--bed2);box-shadow:var(--s);padding:8px 0}
.sw{position:relative}#live{display:block;width:100%;height:auto;max-height:140px;object-fit:contain;cursor:pointer;image-rendering:auto;touch-action:none}
#marks{position:absolute;inset:0;width:100%;height:100%;object-fit:contain;pointer-events:none}
.prog{margin:18px 0 14px;height:26px;border:var(--b);background:var(--plate);overflow:hidden}
.prog div{height:100%;width:0;border-right:var(--b);background:repeating-linear-gradient(-45deg,${SC.scanning} 0 10px,var(--yel) 10px 20px) 0 0/28px 28px;transition:width .3s}
#rv:has(#stop:enabled) #pb{animation:p 1s linear infinite}@keyframes p{to{background-position:28px 0}}
#rv .st{flex:1;min-height:1.4em}#fbad:not(:empty){font-weight:700;border-left:4px solid var(--red);padding-left:8px}
.stop:enabled{background:var(--red);color:#fff}.ok{background:${SC.done}}
#fz{display:block;width:240px;height:64px;border:var(--b)}
${Object.entries(SC)
  .map(([k, c]) => "." + k.split(" ")[0] + "{--c:" + c + "}")
  .join("")}
.tag{display:inline-block;font:700 11px var(--m);background:var(--c,var(--plate));border:2px solid var(--ink);padding:1px 6px;text-transform:uppercase}
.view{display:grid;grid-template-columns:1fr 310px;gap:26px;align-items:start;margin:26px 0}
#bw{background:var(--bed);border:var(--b);box-shadow:var(--s);text-align:center;overflow:hidden}#bw.z{overflow:auto;max-height:80vh;text-align:left}
#big{max-width:100%;vertical-align:top;touch-action:none}#bw.z #big{max-width:none}
aside{box-shadow:8px 8px 0 var(--blue);margin:0}aside .row{margin-top:14px}
.n{display:flex;align-items:end;gap:12px;border-bottom:3px dashed #0003;padding-bottom:8px;margin-bottom:12px}#fno{font:900 80px/.9 var(--d)}
.k{display:grid;grid-template-columns:22px 3em 1fr 44px 44px;gap:8px;align-items:center;padding:6px 0;border-bottom:3px dashed #0002}
.k i{font:900 22px var(--d)}.k button{padding:0}
kbd{font:700 10px var(--m);background:var(--yel);color:var(--ink);border:2px solid var(--ink);padding:0 3px;margin-right:3px;white-space:nowrap;text-transform:none}
.acts{display:grid;grid-template-columns:1fr 1fr 1.3fr 1fr}.acts button{display:flex;flex-direction:column;align-items:center;gap:3px;padding:6px 2px}
@media (hover:none){.k span,.acts kbd{visibility:hidden}}
pre{white-space:pre-wrap;word-break:break-all;max-height:240px;overflow:auto;background:var(--bed);color:#eee;border:var(--b);padding:8px;font-size:12px}
details{color:var(--dim);font-size:12px;margin-top:12px}
#toast{position:fixed;right:16px;bottom:16px;left:108px;max-width:480px;margin-left:auto;background:var(--ink);color:var(--paper);box-shadow:8px 8px 0 var(--red);padding:10px 14px;display:flex;justify-content:space-between;align-items:center;gap:10px;z-index:5}
#toast :focus-visible{outline-color:var(--yel)}
dialog{background:var(--paper);color:var(--ink);border:var(--b);box-shadow:12px 12px 0 var(--ink);padding:18px;max-width:min(92vw,420px)}dialog::backdrop{background:#0006}
#km{position:fixed;inset:10% 10% auto;background:var(--plate);border:var(--b);box-shadow:var(--s);padding:14px;z-index:6;max-height:80vh;overflow:auto}
#km td{padding:3px 10px 3px 0;border:0}
@media (max-width:700px){.view{grid-template-columns:1fr}#toast{left:16px}}`;
const HTML = `<div class="bar"><div class="sw"><canvas id="live" width="1" height="1" aria-label="the strip"></canvas><canvas id="marks" width="1" height="1"></canvas></div></div>
<div class="prog"><div id="pb"></div></div>
<div class="row"><span class="st" id="rst"></span><span class="note" id="bat"></span><span class="note" id="dsr" role="status" hidden></span><button id="dsc" hidden>Cancel</button><button id="inv" aria-pressed="false" disabled title="the whole strip printed (its own balance, over what has come so far)">Invert</button><button id="clr" hidden>Clear queue</button><button id="rsm" hidden>Restart from failed</button><button id="again" hidden>Preview again</button><button id="stop" class="stop" disabled>Stop</button></div>
<div class="note"><span id="fet"></span> <span id="fbad"></span> <span id="gridn"></span></div>
<div class="note" id="qsw" role="status" aria-live="polite"></div>
<canvas id="fz" hidden></canvas>
<div class="view"><div id="bw"><canvas id="big" width="0" height="0"></canvas></div>
<aside><h2><em id="ftab">—</em>Frame</h2><div class="n"><b id="fno">—</b><span id="fst" class="tag"></span></div>
<div class="row"><input id="name" aria-label="Frame name" spellcheck="false" autocomplete="off"></div>
<div id="keys"></div>
<div class="row"><button id="tl" title="turn left">↺</button><button id="tr" title="turn right">↻</button><button id="zm" title="zoom 1:1 / fit">1:1</button></div>
<div class="row acts"><button id="prev" aria-label="previous frame">‹<kbd></kbd></button><button id="skip">Skip<kbd></kbd></button><button id="ok" class="ok">Confirm<kbd></kbd></button><button id="next" aria-label="next frame">›<kbd></kbd></button></div>
<div class="row acts"><button id="sp">Split<kbd></kbd></button><button id="mg">Merge<kbd></kbd></button></div>
<div class="row acts"><button id="un">Undo<kbd></kbd></button><button id="rd">Redo<kbd></kbd></button></div>
<div class="row"><button id="dl">Write</button><button id="dlc" hidden>Cancel</button></div>
<p class="note"><a href="#" id="kh">keys (?)</a></p></aside></div>
<section><h2><em>J</em>Jobs</h2><table id="jobs"></table></section><div id="notes" class="note"></div><div id="fmw" class="note err" style="white-space:pre-line"></div><div id="fadv" class="note"></div>
<details><summary>Log</summary><pre id="log"></pre></details>
<div id="toast" hidden><span id="tt"></span><button id="tc">Cancel</button></div>
<dialog id="dlg"><p id="dq"></p><div class="row"><button id="dr">Rescan (R)</button><button id="dk">Keep old crop (K)</button><button id="dx">Cancel (Esc)</button></div></dialog>
<dialog id="fmd"><p id="fmq"></p><div class="row"><button id="fms">Sweep and update</button><button id="fma">Scan anyway</button></div></dialog>
<div id="km" hidden></div>`;

// ---------------------------------------------------------------- state
let frames = [],
  dec = {},
  landed = [],
  sel = 0,
  task = null,
  scanPx = 0,
  info = {},
  meta = "";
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
// a re-detect under way: the strip.job read before "Preview again"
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
// windows cut here (a replayed job announces them again)
const cutDone = new Set();
// frames of a window scanned but not fetched (no rescan for them; a
// reload fetches again), and why, per window
let unfetched = new Set(),
  fe = {};
// the streamed preview: raw lines not yet fed, begun, the holder grid
// used, its data (td, stream.js) and part (p); waiting: every frame decided, the
// next sealed frame is picked; jobPut: strip.job is the page's
let sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 },
  waiting = 0,
  jobPut = 0,
  jobDirty = 0;
const NN = (n) => String(n).padStart(2, "0"),
  frame = (n) => frames.find((f) => f.n === n);
// a frame's clicks and turn as the page holds them (strip.print: kk,
// turns); the engine is told after, in order
const kOf = (n) => kk[n] || [0, 0, 0, 0],
  turnOf = (n) => turns[n] || 0;
// strip.print into the page's maps (names, clicks, turns), once after
// it loads; setName, click and turn keep them current. A new gen: reads
// sent before are dropped; no change until it is read (gen.ok), none if
// the read fails
async function printSync() {
  const G = (gen = { k: {}, t: {} });
  nm = {};
  kk = {};
  turns = {};
  let ps;
  try {
    ps = await ft("printState");
  } catch (e) {
    st(e.message, 1);
    return;
  }
  if (gen !== G) return;
  for (const p of ps) {
    nm[p.n] = p.name;
    kk[p.n] = p.cmyd;
    turns[p.n] = p.rot;
  }
  G.ok = 1;
}
const autoName = (n) => cur + "_frame" + NN(n);
// every frame scans at the strip's ppi (share planning prices them all on a
// 36 mm long side), so a partial, half or user frame is an ordinary frame
function stateOf(f) {
  return scanning.has(f.n)
    ? "scanning"
    : landed.includes(f.n) && !rescan.has(f.n)
      ? "done"
      : jobOf(f.n)
        ? "queued"
        : failed.has(f.n)
          ? "retry"
          : dec[f.n] || "pending";
}
const started = (f) => /queued|scanning|done/.test(stateOf(f));

// ---------------------------------------------------------------- screen
async function review(s) {
  if (!$("live")) {
    const st_ = document.createElement("style");
    st_.textContent = CSS;
    document.head.append(st_);
    $("rv").innerHTML = HTML;
    wire();
  }
  // the last strip's pending undo save first (it holds its strip and stack)
  await undoFlush();
  frames = [];
  undo = { up: [], re: [] };
  dec = {};
  landed = [];
  sel = 0;
  kk = {};
  turns = {};
  nm = {};
  gen = { k: {}, t: {} };
  scanning.clear();
  tk.clear();
  failed.clear();
  cutDone.clear();
  task = null;
  rescan.clear();
  wins.clear();
  pvOk = 0;
  pvImg = null;
  bigPrint = null;
  bcClear();
  preDrop();
  invReset();
  unfetched.clear();
  fe = {};
  for (const q of qsOn.values()) qsFail(q, "another strip opened");
  qsSaid.clear();
  if ($("qsw")) $("qsw").textContent = "";
  fetchBad();
  fetching("");
  sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 };
  waiting = 0;
  jobPut = 0;
  jobDirty = 0;
  gridNote();
  drawMarks();
  $("jobs").innerHTML = "";
  $("notes").textContent = "";
  $("fmw").textContent = "";
  $("fadv").textContent = "";
  edgeMarks.length = 0;
  for (const k of Object.keys(bandOf)) delete bandOf[k];
  for (const k of Object.keys(refOf)) delete refOf[k];
  $("log").textContent = "";
  $("pb").style.width = "0";
  $("again").hidden = true;
  $("rsm").hidden = true;
  drawBig();
  const snap = await api("/api/tasks").catch(() => ({ tasks: [] }));
  if (!staleQ(snap)) lastQ = snap;
  if (!ctl()) return viewer(snap);
  info = parseKV((await get(S("strip.scan"))) || "");
  holderSay();
  if (typeof arcEnter === "function") arcEnter(s, info);
  scanPx = 0;
  if (info.ppi)
    try {
      scanPx = (await ft("resolutions", [+info.ppi]))[0].px;
    } catch (e) {
      st(e.message, 1);
    }
  resumeOffer();
  await mapBoot().catch((e) => fmSay("focus map: " + e.message));
  const fk = parseKV((await get(S("strip.focus"))) || "");
  fmHolder = fk.holder || ls("hid") || "";
  fmChecked = fk.checked === "1" ? 1 : 0;
  if (fm.warn) fmSay(fm.warn);
  // this strip's preview in the queue and not yet taken in by a page (no
  // strip.preview.job): streamed, the raw read from its start as the
  // live bar reads it; else the strip from its files. The queue's tasks
  // then follow from the snapshot
  const p = snap.tasks.find((x) => x.strip === s && x.kind === "preview");
  if (p && !(await get(S("strip.preview.job")))) {
    liveReset();
    await streamStart();
  } else await load();
  if (s === cur) await onQueue(snap);
}
function parseKV(t) {
  const o = {};
  for (const l of t.split("\n")) {
    const m = l.match(/^(\w+) = (.*)$/);
    if (m) o[m[1]] = m[2];
  }
  return o;
}
const emOf = () =>
  info.emulsion || (ems.find((e) => e.mode === "negative") || ems[0]).id;

// the standard preview's .txt (a header without the engine's keys)
const PVM = () => "px=" + (lv.px || 666) + "\nx=2\nbin=12\n",
  slideOf = () => filmOf(emOf()) === "slide",
  // a part's .txt (its HEADER, the old .raw.txt's keys): as it is when it
  // has px, x and bin, else after the standard preview's
  metaOf = (t) =>
    t && /^px=/m.test(t) && /^x=/m.test(t) && /^bin=/m.test(t)
      ? t
      : PVM() + (t || "");
// strip.print and strip.review: the edits re-attach to frames by number
async function edits() {
  const s = cur;
  const [p, r] = await Promise.all([
    get(S("strip.print")),
    get(S("strip.review")),
  ]);
  if (s !== cur) return;
  dec = {};
  for (const l of (await (r || "")).split("\n")) {
    const m = l.match(/^(\d+) (\w+)$/);
    if (m) dec[+m[1]] = m[2];
  }
  try {
    if (p) await ft("printLoad", p);
    else await ft("printNew", emOf());
  } catch (e) {
    st("strip.print: " + e.message, 1);
    await ft("printNew", emOf());
  }
  if (s !== cur) return;
  await printSync();
}
// the box's last snapshot: a task still there by name goes on from the
// records this browser holds (stream.js)
let lastQ = { tasks: [] };
const taskOf = (s, name) =>
  lastQ.tasks.find((x) => x.strip === s && x.name === name);
const sdOpen = (s, name) => {
  const t = taskOf(s, name);
  return { strip: s, name, id: t ? t.id : 0, live: 1 };
};
// the strip's preview from this browser's copy (stream.js) -> frames (the
// preview replayed through the streaming detector: the same frames it
// showed), decisions, prints. None here but the box ended one
// (strip.preview.job): another browser holds it
async function load() {
  const s = cur;
  const [w, pj] = await Promise.all([
    SD.whole(sdOpen(s, "strip")),
    get(S("strip.preview.job")),
  ]);
  if (s !== cur) return;
  const p = w.p,
    raw = p && p.raw,
    cal = p && p.cal(),
    faul = p && p.faul,
    mt = p && p.head;
  if (!raw || !cal) {
    $("again").hidden = !!pvOpen();
    if (pj) st("preview: " + w.m, 1);
    else if (!$("rst").classList.contains("err")) st("no preview yet");
    return;
  }
  meta = metaOf(mt);
  await edits();
  if (s !== cur) return;
  const row = +(meta.match(/^px=(\d+)/m) || [0, 666])[1] * 6;
  try {
    await ft("streamBegin", cal, meta, faul, slideOf());
    const a = await ft(
        "streamFeed",
        raw.subarray(0, raw.length - (raw.length % row)),
      ),
      b = await ft("streamEnd");
    sv.grid = a.grid || b.grid;
    pvOk = 1;
  } catch (e) {
    return st("preview: " + e.message, 1);
  }
  frames = (await ft("jobJson", meta)).frames;
  await ownJob();
  if (s !== cur) return;
  frames = (await ft("jobJson", meta)).frames;
  gridNote();
  pvImg = await bar(raw, cal);
  // its raw moved to the worker (bar): the copy here let go
  SD.drop(w.td);
  // the frames from the preview at once; scanned windows (tens of MB each)
  // are cut after, each frame redrawn as its print lands
  drawStrip();
  jobs();
  const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
  if (first) await pick(first.n);
  st("");
  const ws = await winFiles();
  for (const n of ws) wins.add(n);
  for (const [i, n] of ws.entries())
    landQ = landQ
      .then(async () => {
        if (s !== cur) return;
        st("loading scanned window " + (i + 1) + "/" + ws.length + " …");
        const got = await cut(n, 1);
        if (s !== cur) return;
        await reprint();
        jobs();
        drawStrip();
        // a frame cut again by a later window is redrawn as well
        if (Array.isArray(got) && got.includes(sel)) {
          stateCtrls(sel);
          await redraw();
        }
        if (i === ws.length - 1) st("");
      })
      .catch((e) => st(e.message, 1));
  // last: after the landing chain, so its status lines do not wipe the
  // "undo history dropped" message
  const undoLast = async () => {
    if (s === cur) await undoLoad((await get(S("strip.job"))) || "");
  };
  if (ws.length) landQ = landQ.then(undoLast);
  else await undoLast();
}
// a strip.job the user's edits built: a user frame, or a number retired
// (next_frame is above every number the frames use)
function isStructural(t) {
  let highest = 0,
    next = 0,
    user = false;
  for (const l of t.split("\n")) {
    const h = l.match(/^\[frame (\d+)\]/);
    if (h) highest = Math.max(highest, +h[1]);
    const ty = l.match(/^type = (\w+)/);
    if (ty && ty[1] === "user") user = true;
    const x = l.match(/^next_frame = (\d+)/);
    if (x) next = +x[1];
  }
  return user || next > highest + 1;
}
// strip.job: the page's (it differs from the box's strip.preview.job):
// its windows (crops) onto the replayed frames; else the page writes it
async function ownJob() {
  const [j, pj] = await Promise.all([
    get(S("strip.job")),
    get(S("strip.preview.job")),
  ]);
  if (j && j !== pj)
    try {
      if (isStructural(j)) {
        // the user's frames, cut again from the replayed rows; the plan is
        // the page's (putJob writes strip.job back, unchanged)
        await ft("framesSet", j);
        frames = (await ft("jobJson", meta)).frames;
        sortFrames();
        await putJob();
        await printFollow();
        jobPut = 1;
        return;
      }
      await ft("streamWindows", j);
      await ft("planLoad", j);
      jobPut = 1;
      return;
    } catch (e) {
      st("strip.job: " + e.message, 1);
    }
  await putJob();
}
// the page's strip.job: its frames planned (ft_share_plan_sizes: skipped
// 0); not while the preview is still coming (its end writes it)
async function putJob() {
  if (!frames.length) return;
  sortFrames(); // the engine's job order: ftw_plan is positional
  if (pvOpen()) {
    jobDirty = 1;
    return;
  }
  const sz = frames.map((f) => (dec[f.n] === "skipped" ? 0 : scanPx));
  if (!sz.some((x) => x > 0)) return;
  try {
    const r = await ft("plan", sz);
    // the frames' engine plans the queue's tasks from it
    await ft.on(W, "planLoad", r.text);
    await api(S("strip.job"), { method: "PUT", body: r.text });
    jobPut = 1;
    jobDirty = 0;
  } catch (e) {
    st("strip.job: " + e.message, 1);
  }
}
const gridNote = () =>
  ($("gridn").textContent = sv.grid
    ? "frames from the holder grid (no gap seen between some frames): check their boxes"
    : "");
// the streamed preview: a new strip's frames from nothing
async function streamStart() {
  sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0, live: 1 };
  frames = [];
  sel = 0;
  waiting = 0;
  pvOk = 0;
  drawMarks();
  meta = PVM();
  // a preview already pulled (its snapshot came first): followed anew,
  // its data so far replayed into this stream
  const j = pvOpen();
  if (j && j.td) pvFollow(j.td);
  await edits();
  jobs();
  gridNote();
  drawBig();
}
// Dmax from a fresh scan's calibration lines (ftw_dmax_measure), kept on
// the box (dmax.txt) for the landing page. Never from a replayed scan: an
// old lamp would be dated today. Why a burst could not be measured goes
// to the landing page's Dmax (dmaxWhy), not over the scan's status.
let dmaxWhy = "";
async function dmaxFrom(cal, head) {
  if (!ctl()) return;
  try {
    const t = await ft("dmaxMeasure", cal, metaOf(head), today());
    await api("/api/dmax.txt", { method: "PUT", body: t });
    dmaxWhy = "";
  } catch (e) {
    dmaxWhy = e.message;
    console.warn("Dmax not measured: " + e.message);
  }
}
// raw lines (whole) to the stream: begun at the first (the part's
// calibration and faulty pixels came before its image)
async function streamGrow(p, b) {
  if (sv.dead) return;
  if (b && b.length) sv.pend.push(b);
  try {
    if (!sv.begun) {
      const cal = p.cal();
      if (!cal) throw new Error("no calibration before the image");
      dmaxFrom(cal, p.head);
      await ft("streamBegin", cal, metaOf(p.head), p.faul, slideOf());
      sv.begun = 1;
      pvOk = 1;
    }
    while (sv.pend.length) {
      const b = sv.pend.shift();
      // its last use: moved to the worker (detached here), not copied
      await sealed(await ft.t("streamFeed", [b.buffer], b));
    }
  } catch (e) {
    sv.dead = 1;
    st("preview frames: " + e.message, 1);
  }
}
// frames the detector sealed: to the list, judged at once, locked
async function sealed(r) {
  if (!r) return;
  if (r.grid && !sv.grid) {
    sv.grid = 1;
    gridNote();
  }
  if (!r.frames.length) return;
  for (const f of r.frames) frames.push(f);
  drawMarks();
  jobs();
  if (!sel || waiting) {
    const p = r.frames.find((f) => stateOf(f) === "pending") || r.frames[0];
    await pick(p.n);
  }
}
// what the preview read off the holder's barcode: Sancho puts it in
// strip.scan before the preview's END (holder: the pick, or for "auto"
// the holder it named; holder_code; holder_note when there is something
// to say: the barcode disagrees with the pick, or "auto" found none)
function holderSay() {
  if (info.holder_note) st("holder: " + info.holder_note, 1);
}
async function holderCheck() {
  const s = cur,
    t = await get(S("strip.scan"));
  if (s !== cur || !t) return;
  info = parseKV(t);
  holderSay();
}
// the preview ended (ok) or stopped: the rest of its lines, the open run
// sealed (ok) or dropped (stopped); strip.preview.job (the frames the
// stream found, ok only) and strip.job if a frame was sealed
async function previewDone(ok, j) {
  const s = cur,
    end = () => {
      j.closed = 1;
      j.state = j.srv;
      sv.live = 0;
    };
  // the box may end before all its data came: the stream to its end
  // (stream.js: its records fed here first)
  if (sv.td) await sv.td.done;
  if (s !== cur) return;
  if (!sv.begun || lv.bad || sv.dead) return end(), load();
  end();
  if (ok)
    await sealed(
      await ft("streamEnd").catch(
        (e) => (st("preview: " + e.message, 1), null),
      ),
    );
  if (ok) await holderCheck();
  if (ok && redetect) await redetectNow();
  if (sv.p) meta = metaOf(sv.p.head);
  if (ok && frames.length)
    await api(S("strip.preview.job"), {
      method: "PUT",
      body: await ft("jobText"),
    }).catch((e) => st("strip.preview.job: " + e.message, 1));
  if (ok && frames.length && info.type === "archive") arcRun(cur, info);
  await putJob();
  pvImg = copyBar();
  // the preview's copy here let go (its file stays: a reload reads it)
  if (sv.td) SD.drop(sv.td);
  drawStrip();
  jobs();
  if (!frames.length) {
    $("again").hidden = false;
    st(ok ? "no frame found" : "stopped: no frame sealed");
  }
}
// the new detection in, the user's frames kept (their numbers, shifted with
// the film), the rest numbered from next_frame; the undo stack goes (its
// snapshots point at the old preview)
async function redetectNow() {
  const old = redetect;
  redetect = "";
  try {
    const r = await ft("framesRedetect", old, meta);
    frames = (await ft("jobJson", meta)).frames;
    sortFrames();
    undoClear();
    st(
      r.shift
        ? "user frames kept (film shifted " +
          r.shift[0].toFixed(1) +
          ", " +
          r.shift[1].toFixed(1) +
          " mm)"
        : r.n.length
          ? "user frames kept in place: no detected frame matched"
          : "",
    );
  } catch (e) {
    st("re-detect: " + e.message, 1);
  }
}
// the strip bar: the preview's raw drawn whole as the live bar draws it
// (no strip.png: the box does no image work), or the live bar copied once
// the preview ended
async function bar(raw, cal) {
  const px = await ft("previewPx"),
    L = px * 6,
    n = Math.floor(raw.length / L);
  if (!n) return null;
  await ft("liveBegin", cal, px);
  // raw's last use (load): moved to the worker
  return barOf(
    await ft.t("liveRows", [raw.buffer], raw.subarray(0, n * L), px),
    n,
  );
}
// engine rows (d.w px across each) -> a bar canvas `lines` wide, `across`
// high: the d.h rows drawn over the first `rows` lines (default one a
// line, d.w px across; lines past them stay black)
function barOf(d, lines, rows = d.h, across = d.w) {
  const o = new OffscreenCanvas(d.w, d.h),
    c = document.createElement("canvas");
  o.getContext("2d").putImageData(
    new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
    0,
    0,
  );
  c.width = Math.max(lines, rows);
  c.height = across;
  const x = c.getContext("2d");
  x.fillStyle = "#000";
  x.fillRect(0, 0, c.width, c.height);
  x.setTransform(0, 1, 1, 0, 0, 0);
  x.drawImage(o, 0, 0, c.height, rows);
  return c;
}
function copyBar() {
  const l = lv.bar || $("live");
  if (l.width < 2) return null;
  const c = document.createElement("canvas");
  c.width = lv.line || l.width;
  c.height = l.height;
  c.getContext("2d").drawImage(l, 0, 0);
  return c;
}
// a window task's name: its frames, then its window hashed (ft("tasks"));
// _g<k>: a rescan of the same window
const WIN = /^w(\d\d(?:\.\d\d)*)_h[0-9a-f]{8}(?:_g\d+)?$/,
  framesOf = (n) => n.match(WIN)[1].split(".").map(Number);
// this strip's window scans, in the order they were scanned (the
// ledger's done window tasks: their data is in this browser, stream.js)
async function winFiles() {
  const led = (await get("/api/ledger")) || "",
    id = {};
  for (const m of led.matchAll(
    /^task id=(\d+) .*?strip=(\S+) kind=\w+ name=(\S+) .*result=done/gm,
  ))
    if (m[2] === cur && WIN.test(m[3])) id[m[3]] = +m[1];
  return Object.keys(id).sort((a, b) => id[a] - id[b]);
}
// a scanned window: its data from this browser's copy (stream.js: the
// box's rest pulled first while it holds the task), then cut -> the
// frames it landed (else nothing). Never throws: a window not whole here
// is said (#fbad): the box's stream broke (lost: its frames wait, a
// reload goes on from what came), else its frames to retry (a rescan)
const fetching = (m) => ($("fet").textContent = m),
  fetchBad = () => ($("fbad").textContent = Object.values(fe).join(" · "));
async function cut(name, quiet) {
  const s = cur;
  let fr = [],
    w = null;
  if (cutDone.has(name)) return;
  try {
    fr = framesOf(name);
    fetching(name + ": reading …");
    // a reload at the window's end: its frames not yet written live
    if (Object.keys(qsGet(s, name)).length) qsFollow(s, name, fr, SD.open(sdOpen(s, name)));
    w = await SD.whole(sdOpen(s, name));
    if (s !== cur) return;
    const p = w.p,
      cal = p && p.cal();
    if (!p || !cal) {
      if (!w.td.lost) for (const x of fr) failed.add(x);
      throw new Error(w.m);
    }
    const raw = p.raw,
      faul = p.faul,
      txt = metaOf(p.head);
    // the share keys ft scan --job appended to the .txt: the page's now
    const ks = keysOf(name) || (await ft("shareKeys", fr, scanPx)),
      mt = new TextEncoder().encode(txt + ks);
    if (s !== cur) return;
    for (const x of fr) unfetched.delete(x);
    delete fe[name];
    fetchBad();
    try {
      const r = await ft("cut", raw, cal, mt, faul);
      // the watch before the frames count as landed (advisory: its
      // trouble is said, never in the way)
      await watch(name, r.frames.map((f) => f.frame), raw, cal, mt, txt, faul).catch((e) =>
        fmSay("focus watch: " + e.message),
      );
      for (const f of r.frames) {
        if (!landed.includes(f.frame)) landed.push(f.frame);
        rescan.delete(f.frame);
        failed.delete(f.frame);
      }
      landed.sort((a, b) => a - b);
      cutDone.add(name);
      return r.frames.map((f) => f.frame);
    } catch (e) {
      if (!quiet) st(name + ": " + e.message, 1);
    }
  } catch (e) {
    if (s !== cur) return;
    if (w && w.td.lost) for (const x of fr) unfetched.add(x);
    fe[name] = name + ": " + e.message;
    fetchBad();
  } finally {
    // its copy here let go (the file stays)
    if (w) SD.drop(w.td);
    if (s === cur) fetching("");
  }
}
async function reprint() {
  if (!landed.length) return;
  try {
    $("notes").textContent = await ft("measure");
  } catch (e) {
    st(e.message, 1);
  }
}

// the strip bar: the preview as it comes in, then strip.png with the boxes
// cal: the engine has the preview's calibration (liveBegin); bad: the
// engine refused; bar: the rows as scanned (#live shows the print over
// them while Invert is on)
const LV0 = () => ({ cal: 0, n: 0, px: 0, line: 0, bad: 0, bar: null });
let lv = LV0();
function liveReset() {
  const c = $("live");
  lv = LV0();
  invReset();
  c.width = 1;
  c.height = 1;
  stripShown = null;
  drawMarks();
}
// the bar sized to n, the image's lines (its header's, or the box's
// progress), until rows are drawn
function liveSize(n) {
  const c = $("live");
  if (!n || !lv.px || lv.line || c.width === n) return;
  c.width = n;
  c.height = lv.px;
  lv.n = n;
  lv.bar = document.createElement("canvas");
  lv.bar.width = n;
  lv.bar.height = lv.px;
  drawMarks();
}
// this strip's preview task followed: its data (stream.js; replayed from
// this browser's file first after a reload) into the live bar and the
// stream, in order; a new preview (sv) leaves it
function pvFollow(td) {
  const g = sv;
  sv.td = td;
  td.on(async (e) => {
    if (sv !== g || e.p && e.p.crop) return;
    if (e.ev === "head") {
      sv.p = e.p;
      meta = metaOf(e.p.head);
    } else if (e.ev === "lines") await liveFeed(e.p, e.b);
  });
}
// the live bar's next rows (whole lines), drawn as scanned and then moved
// to the stream; only the engine refusing stops it (the end then from
// this browser's file: previewDone)
async function liveFeed(p, chunk) {
  const c = $("live");
  if (!lv.bad)
    try {
      if (!lv.px) lv.px = await ft("previewPx");
      liveSize(p.lines || lv.n);
      if (!lv.cal) {
        const cal = p.cal();
        if (!cal) throw new Error("no calibration before the image");
        await ft("liveBegin", cal, lv.px);
        lv.cal = 1;
      }
      // a view, not a copy: liveRows copies it (structured clone),
      // streamFeed then moves it (its last use)
      const d = await ft("liveRows", chunk, lv.px);
      const o = new OffscreenCanvas(d.w, d.h);
      o.getContext("2d").putImageData(
        new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
        0,
        0,
      );
      // into the bar as scanned, and on screen unless the print is
      for (const t of [lv.bar, invShown() ? null : c]) {
        if (!t || t.width < 2) continue;
        const x = t.getContext("2d");
        x.setTransform(0, 1, 1, 0, 0, 0);
        x.drawImage(o, 0, lv.line);
        x.setTransform(1, 0, 0, 1, 0, 0);
      }
      lv.line += d.h;
    } catch (e) {
      lv.bad = 1;
    }
  await streamGrow(p, chunk);
  if (inv.on) invRender();
}
// Invert: the strip printed (the engine's preview science over the
// stream's rows: strip.print's emulsion, the whole strip's own balance,
// measured over every row in so far); off: the bar as scanned. While the
// preview streams it is printed again as rows come, at most every
// INV_EVERY ms (a print takes the worker about a second). key: what img
// was printed for (strip, emulsion, the rows or the end); at: when; a
// toggle keeps both (printed again only when the key moves)
let inv = { on: 0, img: null, key: "", busy: 0, shown: 0, at: 0 };
// the printed strip's px along (the bar shows ~1000 css px of it; a
// print of all ~4800 lines takes the worker seconds)
const INV_EDGE = 1600,
  INV_EVERY = 2000;
function invReset() {
  inv = { on: 0, img: null, key: "", busy: 0, shown: 0, at: 0 };
  const b = $("inv");
  if (b) {
    b.setAttribute("aria-pressed", "false");
    b.disabled = true;
  }
}
const invShown = () => !!(inv.on && inv.shown);
function invToggle() {
  inv.on = inv.on ? 0 : 1;
  $("inv").setAttribute("aria-pressed", inv.on ? "true" : "false");
  drawStrip();
}
async function invRender() {
  const s = cur,
    open = !!pvOpen(),
    b = pvImg || lv.bar,
    k = [s, emOf(), open ? lv.line : "end"].join("|");
  if (!b || inv.busy || k === inv.key) return;
  if (open && inv.img && Date.now() - inv.at < INV_EVERY) return;
  inv.busy = 1;
  inv.at = Date.now();
  try {
    const d = await ft("stripPrint", INV_EDGE);
    if (s !== cur) return;
    inv.img = barOf(d, b.width, d.rows, b.height);
    inv.key = k;
  } catch (e) {
    // while the preview streams: tried again with its next rows
    if (!open) {
      st("invert: " + e.message, 1);
      inv.on = 0;
      $("inv").setAttribute("aria-pressed", "false");
    }
  } finally {
    inv.busy = 0;
  }
  if (s === cur) drawStrip();
}
let stripShown = null;
function drawStrip() {
  const c = $("live");
  // Invert: once the stream has rows (the whole strip in so far)
  $("inv").disabled = !(pvOk && (pvImg || (lv.bar && lv.line)));
  if ($("inv").disabled && inv.on) {
    inv.on = 0;
    $("inv").setAttribute("aria-pressed", "false");
  }
  if (inv.on) invRender();
  const i = inv.on && inv.img ? inv.img : pvImg || lv.bar;
  inv.shown = !!i && i === inv.img;
  // the bar redrawn only when its image changed (another bar or print,
  // or #live resized elsewhere); live rows draw themselves (liveFeed)
  if (i) {
    const w = i.naturalWidth || i.width,
      h = i.naturalHeight || i.height;
    if (i !== stripShown || c.width !== w || c.height !== h) {
      c.width = w;
      c.height = h;
      c.getContext("2d").drawImage(i, 0, 0);
      stripShown = i;
    }
  }
  drawMarks();
}
// the frames over the bar (#marks: the bar itself stays the image, the
// live rows drawn into it): each box in its state's colour, its number
// and state on a dark backing (the word left out where the box is too
// narrow), the selected one ringed white; sized in css px (the bar is
// scaled to fit). Skip as the selected frame allows. marks: what was
// drawn, per frame
let marks = [];
// the labels' text (index.html's --ink)
const INK = "#111";
// a frame left out (skipped): dark stripes over it
function hatch(x, f, k) {
  x.save();
  x.beginPath();
  x.rect(f.x, f.y, f.w, f.h);
  x.clip();
  x.strokeStyle = "#000b";
  x.lineWidth = 5 * k;
  x.beginPath();
  for (let d = -f.h; d < f.w; d += 11 * k) {
    x.moveTo(f.x + d, f.y + f.h);
    x.lineTo(f.x + d + f.h, f.y);
  }
  x.stroke();
  x.restore();
}
const MONO =
  'ui-monospace,"SF Mono","Cascadia Mono","DejaVu Sans Mono",Consolas,Menlo,monospace';
// the pointer in the strip bar's own pixels
function livePos(e) {
  const c = $("live"),
    r = c.getBoundingClientRect();
  return [
    ((e.clientX - r.left) * c.width) / r.width,
    ((e.clientY - r.top) * c.height) / r.height,
  ];
}
const frameAt = (x, y) =>
  frames.find((f) => x >= f.x && x <= f.x + f.w && y >= f.y && y <= f.y + f.h);
// the page's frames in strip order: the engine's job order, so the sizes
// putJob and planFor send positionally land on the right frames
const sortFrames = () => frames.sort((a, b) => a.x - b.x || a.n - b.n);
// one entry: the strip.job text before the edit, and the op, numbers and
// time its header carries (the later ledger's fields); the page's own sets
// are not in it (the rescan set is rebuilt from the difference)
async function undoSnap(op, nums) {
  if (!ctl()) return null;
  const text = await get(S("strip.job"));
  if (!text) return null;
  return {
    text,
    op,
    nums: (nums || []).slice(),
    when: new Date().toISOString().slice(0, 19) + "Z",
  };
}
const undoCount = (u = undo) => u.up.length + u.re.length;
const undoBytes = (u = undo) =>
  [...u.up, ...u.re].reduce((n, e) => n + e.text.length + 48, 0);
// the oldest goes until both caps hold (the undo stack's bottom first;
// 192 KiB keeps the strip.undo PUT under HTTP_BODY_MAX, 262144 B)
function undoTrim(u = undo) {
  while (undoCount(u) > UNDO_MAX || (undoBytes(u) > UNDO_BYTES && undoCount(u) > 1)) {
    (u.up.length ? u.up : u.re).shift();
  }
}
function undoPush(e) {
  if (!e) return;
  undo.re = []; // a new edit drops what could be redone
  e.started = startedNow();
  undo.up.push(e);
  undoTrim();
  saveUndo();
  editButtons();
}
let undoEdit = () => st("undo is not in yet", 1);
// the page's job texts may differ by a trailing newline: compare and write
// them without one
const norm = (t) => (t || "").replace(/\s+$/, "");
// strip.undo: each entry a header line and its job text, then @state and
// the strip.job as it is now (the load-time match check)
function undoFile(u, now) {
  const at = (stack, list) =>
    list
      .map(
        (e, i) =>
          "@" +
          stack +
          " " +
          (list.length - i) +
          " " +
          e.when +
          " " +
          e.op +
          (e.nums.length ? " " + e.nums.join(" ") : "") +
          (e.started && e.started.length
            ? " started " + e.started.join(" ")
            : "") +
          "\n" +
          e.text,
      )
      .join("");
  const body = at("undo", u.up) + at("redo", u.re);
  return now ? body + "@state " + now[0] + "\n" + now[1] : body;
}
let undoT = 0,
  undoSave = null;
// debounced like saveReview: after an edit, an undo and a redo. The strip
// and its stack are taken now: a save that fires after a strip change
// writes the strip it was for
function saveUndo() {
  clearTimeout(undoT);
  const P = ((s) => (f) => "/api/strips/" + s + "/" + f)(cur),
    u = undo;
  undoSave = async () => {
    undoSave = null;
    try {
      const now = [
        new Date().toISOString().slice(0, 19) + "Z",
        norm(await get(P("strip.job"))),
      ];
      let body = undoFile(u, now);
      // the page's cap keeps every PUT under HTTP_BODY_MAX (262144 B)
      while (body.length > UNDO_BYTES + 64 * 1024 && undoCount(u)) {
        (u.up.length ? u.up : u.re).shift();
        body = undoFile(u, now);
      }
      await api(P("strip.undo"), { method: "PUT", body });
    } catch (e) {
      st("strip.undo: " + e.message, 1);
    }
  };
  undoT = setTimeout(() => undoSave && undoSave(), 200);
}
// a pending save now (a strip change: review() resets the stack after it)
async function undoFlush() {
  clearTimeout(undoT);
  if (undoSave) await undoSave();
}
// edits, undos and redos one at a time, in the order asked: each one's
// snapshot, engine op, strip.job PUT and undo push are done before the next
// one reads strip.job
let editQ = Promise.resolve();
function inTurn(fn) {
  const p = editQ.then(fn);
  editQ = p.catch(() => {});
  return p;
}
// the file back: {up, re, state}; null when a line is before the first header
function parseUndo(text) {
  const out = { up: [], re: [], state: null };
  let cur = null,
    body = [];
  const close = () => {
    if (!cur) return;
    const t = body.join("\n");
    if (cur.stack === "state") out.state = t;
    else
      (cur.stack === "undo" ? out.up : out.re).push(
        // the entry's text in the file ends with a newline (undoFile puts the
        // next header on its own line): put it back, so a reload -> save
        // keeps the same text
        Object.assign({}, cur, { text: t + "\n" }),
      );
    cur = null;
    body = [];
  };
  for (const l of text.split("\n")) {
    const h = l.match(
        /^@(undo|redo) (\d+) (\S+) (\w+)((?: \d+)*)(?: started((?: \d+)*))?$/,
      ),
      s = l.match(/^@state (\S+)$/);
    if (h || s) {
      close();
      cur = h
        ? {
            stack: h[1],
            when: h[3],
            op: h[4],
            nums: (h[5] || "").trim().split(" ").filter(Boolean).map(Number),
            started: (h[6] || "")
              .trim()
              .split(" ")
              .filter(Boolean)
              .map(Number),
          }
        : { stack: "state" };
      continue;
    }
    if (cur) body.push(l);
    else if (l.trim()) return null;
  }
  close();
  return out;
}
// strip.undo onto this strip: only when its @state text is the strip.job on
// Sancho (else the job was changed elsewhere: an older page, a re-detect,
// the CLI, and the snapshots are lies)
async function undoLoad(jobText) {
  undo = { up: [], re: [] };
  const text = (await get(S("strip.undo"))) || "";
  if (!text.trim()) return drawMarks();
  const e = parseUndo(text);
  if (!e || e.state === null || norm(e.state) !== norm(jobText)) {
    if (e)
      await api(S("strip.undo"), { method: "PUT", body: "" }).catch(() => {});
    st("undo history dropped: strip.job changed", 1);
    return drawMarks();
  }
  undo = { up: e.up, re: e.re };
  drawMarks();
}
function undoClear() {
  undo = { up: [], re: [] };
  saveUndo();
  editButtons();
}
// a number's state now, also when the frame itself is gone (a merge
// retires one): queued, scanning or done means the edit is settled
const startedN = (n) =>
  scanning.has(n) || landed.includes(n) || !!jobOf(n);
// every number started now: an undo entry's "since the edit" is the rest
const startedNow = () =>
  [...new Set([...frames.map((f) => f.n), ...landed, ...scanning])]
    .filter(startedN)
    .sort((a, b) => a - b);
// a strip.job text's frames: number -> "type|window|include" (the numbers,
// types and windows an undo compares; mm, as the file has them)
function jobFrames(t) {
  const o = {};
  let n = 0;
  for (const l of t.split("\n")) {
    const h = l.match(/^\[frame (\d+)\]$/);
    if (h) {
      n = +h[1];
      o[n] = { type: "", box: "", inc: "yes" };
      continue;
    }
    if (!n) continue;
    const m = l.match(/^(type|window|include) = ([^#]*)/);
    if (m) o[n][m[1] === "window" ? "box" : m[1]] = m[2].trim();
  }
  return o;
}
const frameWord = (f) => f.type + "|" + f.box + "|" + f.inc;
// the numbers whose box, type or presence differ between two job texts
function undoDiff(was, now) {
  const a = jobFrames(was),
    b = jobFrames(now),
    changed = [];
  for (const n of new Set([...Object.keys(a), ...Object.keys(b)].map(Number))) {
    if (!a[n] || !b[n] || frameWord(a[n]) !== frameWord(b[n])) changed.push(n);
  }
  return changed;
}
// one step back (-1) or forward (1): the entry's job text onto the page and
// the engine, the current state onto the other stack; in turn with the edits
undoEdit = (dir) => inTurn(() => undoStep(dir));
async function undoStep(dir) {
  const from = dir < 0 ? undo.up : undo.re,
    to = dir < 0 ? undo.re : undo.up,
    e = from[from.length - 1];
  if (!e) return st(dir < 0 ? "nothing to undo" : "nothing to redo");
  const now = (await get(S("strip.job"))) || "";
  // the numbers this step changes: they are planned in a window of their
  // own and confirmed again (their old cut is not theirs any more)
  const changed = undoDiff(e.text, now);
  // a frame the entry would change that is queued, scanning or done since
  // the edit: refused, the entry stays (and the rescan loop below is not
  // reached: the step never happens). Started before the entry was pushed,
  // or set for a rescan: the step makes it a rescan, as the edit did
  const before = new Set(e.started || []);
  for (const n of changed) {
    if (startedN(n) && !before.has(n) && !rescan.has(n)) {
      return st(
        "frame " +
          n +
          " is " +
          (landed.includes(n) ? "done" : "queued") +
          " since: " +
          (dir < 0 ? "undo" : "redo") +
          " would change it",
        1,
      );
    }
  }
  const here = await undoSnap(e.op, e.nums),
    was = frame(sel);
  let r;
  try {
    r = await ft("framesSet", e.text);
  } catch (err) {
    return st(err.message, 1);
  }
  from.pop();
  if (here) {
    here.started = startedNow();
    to.push(here);
  }
  for (const n of changed) rescan.add(n);
  frames = (await ft("jobJson", meta)).frames;
  sortFrames();
  // the selected frame gone (an undone split's part): the nearest one
  if (!frame(sel) && was && frames.length) sel = nearest(was).n;
  st("");
  await putJob();
  drawStrip();
  jobs();
  maybeStart();
  saveUndo();
  editButtons();
  await printFollow();
  if (frame(sel)) pick(sel);
  return r;
}
// the frame whose middle along is nearest f's
const nearest = (f) =>
  frames.reduce((b, o) =>
    Math.abs(o.x + o.w / 2 - f.x - f.w / 2) <
    Math.abs(b.x + b.w / 2 - f.x - f.w / 2)
      ? o
      : b,
  );
// strip.print after a frame op: the ops run on WS, the prints on W, so W
// takes WS's strip.print when the two differ (then the file too); then the
// page's maps (a new gen)
async function printFollow() {
  let a, b;
  try {
    [a, b] = await Promise.all([
      wpost(WS, "printText", [], []),
      wpost(W, "printText", [], []),
    ]);
  } catch (e) {
    // no strip.print yet: nothing to follow
    return;
  }
  if (a !== b) {
    eg++;
    try {
      await wpost(W, "printLoad", [], [a]);
    } finally {
      eg++;
    }
    savePrint();
  }
  await printSync();
}
// after an edit: the page's frames from the engine's job (its strip order),
// the plan and the screen — the crop's path, for every op
async function afterEdit(r) {
  frames = (await ft("jobJson", meta)).frames;
  sortFrames();
  // the selected frame gone (a merge retires one): the op's kept number
  const moved = !frame(sel) && r && r.n && frame(r.n[0]);
  if (moved) sel = r.n[0];
  drawStrip();
  jobs();
  if (!pvOpen()) await putJob();
  drawStrip();
  jobs();
  maybeStart();
  await printFollow();
  if (moved) pick(sel);
  return r;
}
// a number the edit touched that has been cut already: it needs its own
// window (the queued or done window's data is never cut again for it)
const rescanOf = (touched) => touched.filter((n) => landed.includes(n));
// every op runs through here, in turn: one snapshot before it, one push
// after its strip.job PUT (the save's @state is the text just written).
// touched null: the numbers the op made (an add's)
function doEdit(op, touched, run) {
  return inTurn(async () => {
    const snap = await undoSnap(op, touched);
    let r;
    try {
      r = await run();
    } catch (e) {
      return st(e.message, 1);
    }
    if (snap && !touched) snap.nums = r.n.slice();
    for (const n of rescanOf(touched || [])) {
      rescan.add(n);
      dec[n] = "confirmed";
    }
    await afterEdit(r);
    undoPush(snap);
    return r;
  });
}
function drawMarks() {
  const f0 = frame(sel);
  if (f0) {
    const r = inRun(f0);
    $("skip").disabled = r;
    $("skip").title = r ? RUN(f0) : "";
  }
  const c = $("live"),
    o = $("marks"),
    w = c.width,
    h = c.height;
  o.width = w;
  o.height = h;
  marks = [];
  const cw = Math.min(c.clientWidth, (c.clientHeight * w) / h),
    k = cw > 0 && w > 1 ? w / cw : 1,
    x = o.getContext("2d"),
    pad = 3 * k,
    big = 13 * k,
    small = 11 * k;
  x.textBaseline = "top";
  for (const f of frames) {
    const s = stateOf(f),
      on = f.n === sel,
      lw = (on ? 4 : 2) * k;
    if (s === "skipped") hatch(x, f, k);
    x.lineWidth = lw;
    x.strokeStyle = SC[s];
    x.strokeRect(f.x + lw / 2, f.y + lw / 2, f.w - lw, f.h - lw);
    if (on) {
      x.lineWidth = 2 * k;
      x.strokeStyle = "#fff";
      const d = lw + k;
      x.strokeRect(f.x + d, f.y + d, f.w - 2 * d, f.h - 2 * d);
    }
    // the split line: where `c` would cut the selected frame
    if (on && cutAt > f.x && cutAt < f.x + f.w) {
      x.save();
      x.setLineDash([5 * k, 4 * k]);
      x.lineWidth = 2 * k;
      x.strokeStyle = "#fff";
      x.beginPath();
      x.moveTo(cutAt, f.y);
      x.lineTo(cutAt, f.y + f.h);
      x.stroke();
      x.restore();
    }
    // the lines that fit: the number, the state whole or a word a line
    const room = f.w - 2 * lw - 4 * pad,
      L = [[String(f.n), "bold " + big + "px " + MONO, INK, big]];
    x.font = "bold " + big + "px " + MONO;
    if (x.measureText(L[0][0]).width <= room) {
      x.font = small + "px " + MONO;
      const ws = x.measureText(s).width <= room ? [s] : s.split(" ");
      if (ws.every((t) => x.measureText(t).width <= room))
        for (const t of ws) L.push([t, x.font, INK, small]);
    }
    const tall = () => L.reduce((a, l) => a + l[3] * 1.15, 2 * pad);
    while (L.length > 1 && tall() > f.h - 2 * lw - 2 * pad) L.pop();
    if (L.length === 2 && L[1][0] !== s) L.pop();
    let tw = 0;
    const th = tall() - pad;
    for (const [t, fo] of L) {
      x.font = fo;
      tw = Math.max(tw, x.measureText(t).width);
    }
    const x0 = f.x + lw + (on ? 3 * k : 0) + pad,
      y0 = f.y + lw + (on ? 3 * k : 0) + pad;
    x.fillStyle = SC[s];
    x.fillRect(x0, y0, tw + 2 * pad, th + pad);
    let y = y0 + pad;
    for (const [t, fo, col, sz] of L) {
      x.font = fo;
      x.fillStyle = col;
      x.fillText(t, x0 + pad, y);
      y += sz * 1.15;
    }
    marks.push({ n: f.n, state: s, on, text: L.map((l) => l[0]).join(" ") });
  }
  // the edge check's out-of-band blocks: a band along the strip
  x.fillStyle = "rgba(220, 40, 40, 0.35)";
  for (const [a, z] of edgeMarks) x.fillRect(a, 0, z - a, h);
  if (lvDrag && lvDrag.moved) {
    const x0 = Math.min(lvDrag.x0, lvDrag.x1),
      y0 = Math.min(lvDrag.y0, lvDrag.y1);
    x.save();
    x.setLineDash([6 * k, 4 * k]);
    x.lineWidth = 2 * k;
    x.strokeStyle = SC.confirmed;
    x.strokeRect(
      x0,
      y0,
      Math.abs(lvDrag.x1 - lvDrag.x0),
      Math.abs(lvDrag.y1 - lvDrag.y0),
    );
    x.restore();
  }
  editButtons();
}
// the large view's prints as ImageBitmaps, by everything they were
// printed from (frame, edge, source, clicks, turn, emulsion and eg:
// index.html, bumped by each call that changes what a print reads);
// the least recently used goes first past 8 or 64 MB; the one on screen
// is never closed
const BC = new Map(),
  BC_MAX = 8,
  BC_BYTES = 64 << 20;
const bcKey = (n, edge, src) =>
  [n, edge, src, kOf(n).join(" "), turnOf(n), emOf(), eg].join("|");
function bcGet(key) {
  const e = BC.get(key);
  if (!e) return null;
  BC.delete(key);
  BC.set(key, e);
  return e.bm;
}
function bcPut(key, bm) {
  BC.set(key, { bm, bytes: bm.width * bm.height * 4 });
  let total = 0;
  for (const e of BC.values()) total += e.bytes;
  for (const [k, e] of BC) {
    if (BC.size <= BC_MAX && total <= BC_BYTES) break;
    if (k === key || e.bm === bigPrint) continue;
    e.bm.close();
    total -= e.bytes;
    BC.delete(k);
  }
}
function bcClear() {
  for (const e of BC.values()) if (e.bm !== bigPrint) e.bm.close();
  BC.clear();
}
// frame n's print at edge px along: cached, else printed (display once
// landed, else the preview's); null without either. keep 0: not cached
// (1:1 zoom). The key is taken before the call: the state it was asked for
async function printFor(n, edge, keep = 1) {
  const src = landed.includes(n) ? "display" : pvOk ? "previewPrint" : "";
  if (!src) return null;
  const key = bcKey(n, edge, src),
    hit = keep && bcGet(key);
  if (hit) return hit;
  const d = await ft(src, n, edge),
    bm = await createImageBitmap(
      new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
    );
  if (keep) bcPut(key, bm);
  return bm;
}
// the selection's neighbours printed while the worker is idle (no call
// in flight or queued: index.html's calls), one at a time, each at the
// edge it will be shown at; a user action drops the ones not yet started
let pre = [],
  preBusy = 0,
  preT = 0;
function prefetch() {
  const i = frames.findIndex((f) => f.n === sel);
  pre =
    zoomed || i < 0 ? [] : [frames[i - 1], frames[i + 1]].filter(Boolean);
  preNext();
}
const preDrop = () => (pre = []);
function preNext() {
  if (preBusy || !pre.length) return;
  if (calls.size) {
    clearTimeout(preT);
    preT = setTimeout(preNext, 100);
    return;
  }
  const f = pre.shift();
  preBusy = 1;
  printFor(f.n, edgeOf(f))
    .catch(() => null)
    .finally(() => {
      preBusy = 0;
      preNext();
    });
}

// the large view: the print in its box, the strip around it, the crop
let G = null,
  drag = null,
  bigPrint = null;
// the strip image the large view sits on
const stripImg = () =>
  (inv.on && inv.img) ||
  pvImg ||
  (lv.line && $("live").width > 1 ? $("live") : null);
// the large view's geometry for frame f turned r on image I: the view V
// (the frame and a margin, within I), its turned size tw x th, scale k
function viewOf(f, r, I) {
  const m = 0.12 * Math.max(f.w, f.h),
    iw = I ? I.naturalWidth || I.width : f.x + f.w + m,
    ih = I ? I.naturalHeight || I.height : f.y + f.h + m,
    V = { x: Math.max(0, f.x - m), y: Math.max(0, f.y - m) };
  V.w = Math.min(iw, f.x + f.w + m) - V.x;
  V.h = Math.min(ih, f.y + f.h + m) - V.y;
  const dpr = devicePixelRatio,
    tw = r % 180 ? V.h : V.w,
    th = r % 180 ? V.w : V.h,
    CW = Math.round($("bw").clientWidth * dpr),
    CH = Math.round(Math.min(innerHeight * 0.66, 640) * dpr);
  return { V, tw, th, k: Math.min(CW / tw, CH / th) };
}
// frame f's print edge in canvas px (drawBig's and prefetch's: one key)
const edgeOf = (f) =>
  Math.round(viewOf(f, turnOf(f.n), stripImg()).k * Math.max(f.w, f.h));
let zoomBm = null;
async function drawBig(tok) {
  const c = $("big"),
    f = frame(sel);
  if (!f) {
    c.width = c.height = 0;
    return;
  }
  const dpr = devicePixelRatio,
    r = turnOf(f.n);
  // a print asked before the frame landed (or after it) is not drawn
  const was = landed.includes(f.n),
    moved = () => sel !== f.n || stale(tok) || landed.includes(f.n) !== was;
  if (zoomed) {
    const z = await printFor(f.n, 2e4, 0);
    if (moved()) {
      if (z) z.close();
      return;
    }
    // 1:1 prints are not cached: only the current one is held
    if (zoomBm && zoomBm !== z) zoomBm.close();
    bigPrint = zoomBm = z;
    if (!bigPrint) return;
    c.width = bigPrint.width;
    c.height = bigPrint.height;
    c.style.width = c.width / dpr + "px";
    c.getContext("2d").drawImage(bigPrint, 0, 0);
    G = null;
    return;
  }
  c.style.width = "";
  const I = stripImg(),
    { V, tw, th, k } = viewOf(f, r, I);
  c.width = Math.round(tw * k);
  c.height = Math.round(th * k);
  G = {
    k,
    r,
    cx: c.width / 2,
    cy: c.height / 2,
    vx: V.x + V.w / 2,
    vy: V.y + V.h / 2,
    dpr,
  };
  const x = c.getContext("2d");
  x.fillStyle = BED;
  x.fillRect(0, 0, c.width, c.height);
  x.setTransform(1, 0, 0, 1, 0, 0);
  x.translate(G.cx, G.cy);
  x.rotate((r * Math.PI) / 180);
  x.scale(k, k);
  x.translate(-G.vx, -G.vy);
  // the frame from the strip bar stands in at once (turned with it); the
  // print at full size replaces it
  const B = drag ? drag.box : f;
  if (I) {
    x.globalAlpha = 0.4;
    x.drawImage(I, V.x, V.y, V.w, V.h, V.x, V.y, V.w, V.h);
    x.globalAlpha = 1;
    if (!bigPrint) x.drawImage(I, B.x, B.y, B.w, B.h, B.x, B.y, B.w, B.h);
  }
  x.setTransform(1, 0, 0, 1, 0, 0);
  const S = toScreen(B);
  if (!bigPrint) {
    const n = f.n,
      p = await printFor(n, edgeOf(f));
    if (moved()) return;
    bigPrint = p;
  }
  if (bigPrint) x.drawImage(bigPrint, S.x, S.y, S.w, S.h);
  x.strokeStyle = started(f) && !rescan.has(f.n) ? SC.done : SC.confirmed;
  x.lineWidth = 2 * dpr;
  x.strokeRect(S.x, S.y, S.w, S.h);
  x.fillStyle = x.strokeStyle;
  const h = 7 * dpr;
  for (const [px, py] of [
    [0, 0],
    [0.5, 0],
    [1, 0],
    [0, 0.5],
    [1, 0.5],
    [0, 1],
    [0.5, 1],
    [1, 1],
  ])
    x.fillRect(S.x + px * S.w - h / 2, S.y + py * S.h - h / 2, h, h);
}
// strip px <-> canvas px through G (rotation r about the view's centre)
function rot(dx, dy, deg) {
  const a = (deg * Math.PI) / 180,
    c = Math.round(Math.cos(a)),
    s = Math.round(Math.sin(a));
  return [dx * c - dy * s, dx * s + dy * c];
}
function toScreen(b) {
  const p = [
    [b.x, b.y],
    [b.x + b.w, b.y + b.h],
  ].map(([x, y]) => {
    const [u, v] = rot(x - G.vx, y - G.vy, G.r);
    return [G.cx + u * G.k, G.cy + v * G.k];
  });
  return {
    x: Math.min(p[0][0], p[1][0]),
    y: Math.min(p[0][1], p[1][1]),
    w: Math.abs(p[1][0] - p[0][0]),
    h: Math.abs(p[1][1] - p[0][1]),
  };
}
function toStrip(S) {
  const p = [
    [S.x, S.y],
    [S.x + S.w, S.y + S.h],
  ].map(([x, y]) => {
    const [u, v] = rot((x - G.cx) / G.k, (y - G.cy) / G.k, -G.r);
    return [G.vx + u, G.vy + v];
  });
  return {
    x: Math.min(p[0][0], p[1][0]),
    y: Math.min(p[0][1], p[1][1]),
    w: Math.abs(p[1][0] - p[0][0]),
    h: Math.abs(p[1][1] - p[0][1]),
  };
}
function cpos(e) {
  const c = $("big"),
    r = c.getBoundingClientRect();
  return [
    ((e.clientX - r.left) * c.width) / r.width,
    ((e.clientY - r.top) * c.height) / r.height,
  ];
}
function onDown(e) {
  const f = frame(sel);
  if (!G || !f) return;
  const [x, y] = cpos(e),
    S = toScreen(f),
    t = 10 * G.dpr;
  const L = Math.abs(x - S.x) < t,
    R = Math.abs(x - S.x - S.w) < t,
    T = Math.abs(y - S.y) < t,
    B = Math.abs(y - S.y - S.h) < t,
    inside = x > S.x && x < S.x + S.w && y > S.y && y < S.y + S.h;
  if (!(L || R || T || B || inside)) return;
  drag = {
    L,
    R,
    T,
    B,
    move: !(L || R || T || B),
    x0: x,
    y0: y,
    S0: S,
    box: { x: f.x, y: f.y, w: f.w, h: f.h },
  };
  $("big").setPointerCapture(e.pointerId);
}
function onMove(e) {
  if (!drag) return;
  const [x, y] = cpos(e),
    dx = x - drag.x0,
    dy = y - drag.y0,
    S = Object.assign({}, drag.S0),
    mn = 24 * G.dpr;
  if (drag.move) {
    S.x += dx;
    S.y += dy;
  } else {
    if (drag.L) {
      S.x += Math.min(dx, S.w - mn);
      S.w -= Math.min(dx, S.w - mn);
    }
    if (drag.R) S.w = Math.max(mn, S.w + dx);
    if (drag.T) {
      S.y += Math.min(dy, S.h - mn);
      S.h -= Math.min(dy, S.h - mn);
    }
    if (drag.B) S.h = Math.max(mn, S.h + dy);
  }
  drag.box = toStrip(S);
  drag.moved = 1;
  drawBig();
}
async function onUp() {
  if (!drag) return;
  const d = drag,
    f = frame(sel);
  drag = null;
  if (!d.moved || !f) return drawBig();
  await crop(f, d.box);
}
// a crop: the job's window, kept (strip.job); a frame already in a scan
// asks first
async function crop(f, b) {
  if (started(f) && !rescan.has(f.n)) {
    const a = await ask(
      "Frame " +
        f.n +
        " is already " +
        (stateOf(f) === "done" ? "scanned" : stateOf(f)) +
        ". A new crop needs a rescan.",
    );
    if (a !== "rescan") return drawBig();
    rescan.add(f.n);
    dec[f.n] = "confirmed";
    saveReview();
  }
  return inTurn(() => cropNow(f, b));
}
// the crop, in turn with the other edits
async function cropNow(f, b) {
  // no strip.job yet (the live preview writes it at its end): the crop
  // goes on, with no undo entry (the stream's job is not a snapshot)
  const snap = await undoSnap("crop", [f.n]);
  // the engine cuts the frame again; strip.job keeps the window (at the
  // preview's end while it runs: the box writes strip.job then)
  try {
    await ft("frameBox", f.n, [b.x, b.y, b.w, b.h], meta);
    Object.assign(f, { x: b.x, y: b.y, w: b.w, h: b.h });
    sortFrames(); // the engine's job order moved with the crop
    if (!pvOpen()) await putJob();
    bigPrint = null;
    await drawBig();
    drawStrip();
    jobs();
    maybeStart();
    undoPush(snap);
  } catch (e) {
    st(e.message, 1);
    drawBig();
  }
}
// the selected frame split at the split line (else its middle along): two
// USER frames touching there, the upper keeping the number
async function splitFrame() {
  const f = frame(sel);
  if (!f) return;
  // a frame in an open task is not touched: stop or unconfirm it first
  if (jobOf(f.n)) return st(RUN(f), 1);
  // the split line (hover), else the last tap on it (touch), else the
  // middle along
  const inside = (x) => x > f.x && x < f.x + f.w,
    at = inside(cutAt)
      ? cutAt
      : tapAt && tapAt.n === f.n && inside(tapAt.x)
        ? tapAt.x
        : f.x + f.w / 2;
  const r = await doEdit("split", [f.n], () =>
    ft("frameSplit", f.n, at, meta),
  );
  if (r) st("");
}
// the selected frame merged with the next one in strip order: one USER
// frame, their union (the gap between them included, no question asked)
async function mergeNext() {
  const f = frame(sel);
  if (!f) return;
  const i = frames.indexOf(f),
    next = frames[i + 1];
  if (!next) return st("frame " + f.n + " is the last frame: nothing to merge", 1);
  // neither frame may be in an open task
  for (const n of [f.n, next.n]) {
    const o = frame(n);
    if (o && jobOf(n)) return st(RUN(o), 1);
  }
  const r = await doEdit("merge", [f.n, next.n], () =>
    ft("frameMerge", f.n, meta),
  );
  if (r) st("");
}
const ask = (q) =>
  new Promise((y) => {
    const d = $("dlg");
    $("dq").textContent = q;
    d.showModal();
    const done = (v) => {
      d.close();
      d.onkeydown = null;
      y(v);
    };
    $("dr").onclick = () => done("rescan");
    $("dk").onclick = () => done("keep");
    $("dx").onclick = () => done("cancel");
    d.oncancel = (e) => {
      e.preventDefault();
      done("cancel");
    };
    d.onkeydown = (e) => {
      const k = e.key.toLowerCase();
      if (k === "r") done("rescan");
      else if (k === "k") done("keep");
    };
  });

// the selected frame's state and write button (a landing changes them)
function stateCtrls(n) {
  const f = frame(n);
  $("fst").className = "tag " + stateOf(f);
  $("fst").textContent = stateOf(f);
  $("dl").disabled = !landed.includes(n);
  $("dl").title = dlWhere();
}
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
// the large view printed again after a click or a turn: requests
// coalesce; one render at a time draws the latest state, the ones asked
// in between are never drawn; a render whose state is no longer wanted
// is thrown away (stale). Its promise: the render that draws this state
let render = { want: 0, busy: 0, done: Promise.resolve() };
const stale = (tok) => tok !== undefined && tok !== render.want;
function redraw() {
  render.want++;
  if (render.busy) return render.done;
  render.busy = 1;
  return (render.done = (async () => {
    try {
      for (let done = -1; done !== render.want; ) {
        done = render.want;
        bigPrint = null;
        await drawBig(done);
      }
    } catch (e) {
      st(e.message, 1);
    } finally {
      render.busy = 0;
    }
  })());
}
// a frame's clicks and turn read from the engine (gen: the page's
// changes to them, per strip.print read, k clicks and t turn); a change
// made while the reads were in flight is newer than their answer, which
// is dropped for that field; an answer for a strip (or a read of
// strip.print) left behind is dropped; a read that fails sets nothing
async function readPrint(n) {
  const G = gen,
    gk = G.k[n],
    gt = G.t[n];
  let k, r;
  try {
    k = await ft("printGet", n);
    r = await ft("rotation", n);
  } catch (e) {
    st(e.message, 1);
    return;
  }
  if (gen !== G) return;
  if (G.k[n] === gk) kk[n] = k;
  if (G.t[n] === gt) turns[n] = r;
}
// a change to frame n by the page (f: "k" clicks, "t" turn): none until
// strip.print is read (one made before would overwrite the saved clicks
// and turn)
function change(n, f) {
  if (!n || !gen.ok) return 0;
  gen[f][n] = (gen[f][n] || 0) + 1;
  return 1;
}
// the engine refused a click or a turn: its real state read back
async function resync(n, e) {
  await readPrint(n);
  if (n === sel) {
    keys(kOf(n));
    redraw();
  }
  st(e.message, 1);
}
// clicks and turns: the page's state and #keys at once, the engine told
// in order (the worker runs calls in order), one render for the latest
function click(i, d) {
  preDrop();
  const n = sel;
  // the selected frame gone (a merge, an undo): nothing to change
  if (!frame(n)) return;
  if (!change(n, "k")) return;
  const k = kOf(n).slice();
  k[i] += d;
  kk[n] = k;
  keys(k);
  ft("clicks", n, k).catch((e) => resync(n, e));
  redraw();
  savePrint();
  drawMarks();
}
function reset() {
  preDrop();
  const n = sel;
  // the selected frame gone (a merge, an undo): nothing to change
  if (!frame(n)) return;
  if (!change(n, "k")) return;
  kk[n] = [0, 0, 0, 0];
  keys(kk[n]);
  ft("clicks", n, kk[n]).catch((e) => resync(n, e));
  redraw();
  savePrint();
  drawMarks();
}
function turn(d) {
  preDrop();
  const n = sel;
  // the selected frame gone (a merge, an undo): nothing to change
  if (!frame(n)) return;
  if (!change(n, "t")) return;
  turns[n] = (turnOf(n) + d + 360) % 360;
  ft("rotate", n, turns[n]).catch((e) => resync(n, e));
  redraw();
  savePrint();
  drawMarks();
}
let putT = 0;
function savePrint() {
  clearTimeout(putT);
  putT = setTimeout(async () => {
    try {
      await api(S("strip.print"), {
        method: "PUT",
        body: await ft("printText"),
      });
    } catch (e) {
      st(e.message, 1);
    }
  }, 300);
}
let revT = 0;
function saveReview() {
  clearTimeout(revT);
  revT = setTimeout(async () => {
    try {
      await api(S("strip.review"), {
        method: "PUT",
        body:
          frames
            .map(
              (f) =>
                f.n + " " + (dec[f.n] || "pending"),
            )
            .join("\n") + "\n",
      });
    } catch (e) {
      st(e.message, 1);
    }
  }, 200);
}
async function setName() {
  const n = sel,
    v = $("name").value.trim();
  try {
    await ft("setName", n, v === autoName(n) ? "" : v);
    nm[n] = v === autoName(n) ? "" : v;
    jobs();
    savePrint();
    st("");
  } catch (e) {
    st(e.message, 1);
  }
}
function decide(d) {
  const f = frame(sel);
  if (!f) return;
  const j = jobOf(f.n);
  want[f.n] = d;
  if (j && d !== "confirmed" && stateOf(f) !== "done") {
    if (j.state !== "queued") return st(RUN(f), 1);
    return unconfirm(f, j, d);
  }
  if (started(f) && d === "pending")
    return st("frame " + f.n + " is " + stateOf(f) + ": its decision stays", 1);
  if (d === "confirmed") failed.delete(f.n); // a retry: sent again
  dec[f.n] = d;
  saveReview();
  jobs();
  drawStrip();
  if (d !== "pending") {
    const i = frames.indexOf(f),
      nx = frames
        .slice(i + 1)
        .concat(frames.slice(0, i))
        .find((g) => stateOf(g) === "pending");
    if (nx) pick(nx.n);
    else {
      pick(f.n);
      waiting = 1;
    }
  }
  maybeStart();
}
// a frame out of its queued window task: the task dropped (DELETE; one
// that started meanwhile is stopped: its other frames to retry) and its
// other frames, still confirmed, sent again at once as their own window
// (re-planned). A decision made after it (want: the last one per frame)
// wins: then nothing changes here
const want = {};
const unconfirm = (f, j, d) =>
  (bq = bq
    .then(async () => {
      if (want[f.n] !== d) return maybeStart();
      let rest = [];
      if (!j.closed && j.frames.includes(f.n)) {
        const r = await fetch("/api/tasks/" + j.id, {
            method: "DELETE",
            headers: H(),
          }),
          o = await r.json().catch(() => ({}));
        if (!r.ok && r.status !== 404)
          throw new Error(o.error || r.status + " " + r.statusText);
        if (o.was === "stopping") j.stopping = 1;
        else {
          tk.delete(j.id);
          rest = j.frames.filter((n) => n !== f.n);
        }
      }
      dec[f.n] = d;
      saveReview();
      jobs();
      drawStrip();
      if (rest.length) enqueue(rest);
    })
    .catch((e) => st(e.message, 1)));
// a frame of the job that runs (not yet landed): no decision change, its
// job's Stop instead
const inRun = (f) => {
    const j = jobOf(f.n);
    return !!j && j.state !== "queued" && stateOf(f) !== "done";
  },
  RUN = (f) =>
    "frame " +
    f.n +
    " is in the job scanning now: Stop ends that job (its frames to retry)";
// the arrows step in strip order (the frames array's order), not by number
function step(d) {
  const i = frames.findIndex((f) => f.n === sel) + d;
  if (i >= 0 && i < frames.length) pick(frames[i].n);
}

// the job list; confirmed frames go to the box's batch (a FIFO of jobs
// run one after the other) a moment after the last decision
// one row per frame, keyed by its number; a cell is set only when its
// text changed, the rows rebuilt only when the frame list did; names
// from the page's map (nm), no worker call
let jobRows = new Map();
// a state in its tag (class: the state; t: the text, escaped)
const tag = (c, t) =>
  '<i class="tag ' +
  c +
  '">' +
  t.replace(/&/g, "&amp;").replace(/</g, "&lt;") +
  "</i>";
function jobs() {
  const t = $("jobs"),
    ns = frames.map((f) => f.n).join();
  if (t.dataset.ns !== ns || !t.rows.length) {
    t.innerHTML = "<tr><th>Frame</th><th>Name</th><th>State</th></tr>";
    jobRows = new Map();
    for (const f of frames) {
      const r = t.insertRow();
      r.insertCell().textContent = f.n;
      r.insertCell();
      r.insertCell();
      jobRows.set(f.n, r);
    }
    t.dataset.ns = ns;
  }
  for (const f of frames) {
    const r = jobRows.get(f.n),
      name = nm[f.n] || autoName(f.n),
      s = stateOf(f);
    if (r.cells[1].textContent !== name) r.cells[1].textContent = name;
    if (r.cells[2].textContent !== s) r.cells[2].innerHTML = tag(s, s);
  }
  batInd();
}
// the queue, said: this strip's frames still to come; Clear (shown with
// a queued task) drops the queued tasks, box-wide, their frames to retry
function batInd() {
  const left = new Set();
  let q = 0;
  for (const j of tk.values())
    if (!j.closed && j.kind !== "preview") {
      if (j.state === "queued") q = 1;
      for (const n of j.frames)
        if (!landed.includes(n) || rescan.has(n)) left.add(n);
    }
  $("bat").textContent = left.size
    ? "Scanning · " +
      left.size +
      " frame" +
      (left.size > 1 ? "s" : "") +
      " left"
    : "";
  $("clr").hidden = !q;
}
// through bq: no enqueue or unconfirm between the DELETE and the frames
// marked
const clearQ = () =>
  (bq = bq
    .then(async () => {
      await api("/api/tasks?state=queued", { method: "DELETE" });
      for (const [id, j] of tk)
        if (j.state === "queued" && j.kind !== "preview") {
          for (const n of j.frames) if (dec[n] === "confirmed") failed.add(n);
          tk.delete(id);
        }
      jobs();
      drawMarks();
      st("queue cleared: its frames to retry (Confirm)");
    })
    .catch((e) => st(e.message, 1)));
const ended = (s) => /^(done|failed|stopped)$/.test(s);
// the open window task a frame is in: queued, running, waiting, or ended
// with its end not handled here yet (its window landing)
const jobOf = (n) =>
  [...tk.values()].find(
    (j) => !j.closed && j.kind !== "preview" && j.frames.includes(n),
  );
// this strip's preview, while its lines are still coming (the page's
// view: until the last line of its data is fed, whatever the box
// says)
const pvOpen = () =>
  [...tk.values()].find((j) => j.kind === "preview" && !j.closed);
// a window task whose sweep waits for the page's answer (or is not
// answered yet): the windows after it wait for its offset
const sweeping = () =>
  [...tk.values()].some(
    (j) => !j.closed && j.body && j.body.focus.sweep && !j.answered,
  );
// full: a POST got 507; live: the box's queued|running|waiting task
// ids, as the last snapshot had them
let startT = 0,
  startMs = 3000,
  bq = Promise.resolve(),
  full = 0,
  live = new Set();
const wins = new Set();
// the focus map (Sancho's focusmap.txt, specs 2026-11-14 and 2026-11-16):
// read once per page; the engine's copy is kept in step with every line
// this page PUTs. fmHolder: this strip's holder id (strip.focus, else the
// browser's last pick); fmChecked: its peek is done
const fm = { ok: 0, holders: [], warn: "" };
let fmHolder = "",
  fmChecked = 0;
const ymd = () => {
  const d = new Date();
  return d.getFullYear() * 10000 + (d.getMonth() + 1) * 100 + d.getDate();
};
async function mapBoot() {
  if (fm.ok || !ctl()) return;
  const [t, s] = await Promise.all([
    get("/api/focusmap"),
    api("/api/focusmap/status").catch(() => null),
  ]);
  fm.warn = "";
  try {
    await ft("focusmapLoad", t || "");
  } catch (e) {
    await ft("focusmapLoad", "");
    fm.warn = "focus map unreadable (" + e.message + "): treated as empty";
  }
  fm.holders = await ft("focusmapHolders");
  fm.ok = 1;
  if (s && s.state === "missing" && !s.cells)
    fm.warn = "no focus map: first strips will sweep";
  if (s && s.state === "corrupt")
    fm.warn =
      "focus map corrupt (kept as focusmap.txt.bad): starting empty, first strips will sweep";
  if (s && s.store_failed)
    fm.warn = "focus map not saved to flash: retried at the next job end";
}
// a line into Sancho's map (the engine's copy has it already)
const mapPut = (line) =>
  api("/api/focusmap", { method: "PUT", body: line }).catch((e) =>
    fmSay("focus map: " + e.message),
  );
// the focus map's warnings, one per line, until the strip changes
function fmSay(m) {
  const el = $("fmw"),
    old = el.textContent ? el.textContent.split("\n") : [];
  if (!old.includes(m)) el.textContent = old.concat(m).join("\n");
}
// the passive in-scan watch (spec 7): no extra moves; advisory, the
// thresholds untuned (libft's FT_FOCUS_CHECK_T_REF / _T_NR). Each
// landed window: its frames' band ratio (their median) against the
// landed windows' median; the checked window also against its own
// check crop at the same offset
const T_REF = 0.8,
  T_NR = 0.7,
  bandOf = {},
  refOf = {};
const med = (a) => {
  const s = a.slice().sort((x, y) => x - y),
    h = s.length >> 1;
  return s.length % 2 ? s[h] : (s[h - 1] + s[h]) / 2;
};
async function watch(name, fs, raw, cal, mt, txt, faul) {
  const rs = [];
  for (const n of fs) {
    const r = await ft("bandRatio", n);
    if (r.ratio != null) rs.push(r.ratio);
  }
  if (rs.length) bandOf[name] = med(rs);
  const j = [...tk.values()].find((x) => x.name === name),
    px = +((/(^|\n)px=(\d+)/.exec(txt) || [])[2] || 0);
  if (j && j.src === "check" && j.body && j.body.focus.crop && px) {
    const c = j.body.focus.crop,
      win = j.body.window,
      k = 25400 / win.ppi,
      y0 = Math.round((c.y - win.y) / k),
      ny = Math.round(c.h / k),
      at = j.sharp.find(([o]) => o === j.scan);
    if (at && at[1] > 0) {
      // only the region's lines go to the engine: a slice of its own,
      // moved (a subarray would clone the whole window)
      const region = raw.slice(y0 * px * 6, (y0 + ny) * px * 6),
        r = await ft.t(
          "regionSharp",
          [region.buffer],
          region,
          cal,
          mt,
          faul,
          Math.round((c.x - win.x) / k),
          Math.round(c.w / k),
          0,
          ny,
        );
      if (r.sharp != null) refOf[name] = r.sharp / at[1];
    }
  }
  watchSay();
}
function watchSay() {
  const names = Object.keys(bandOf),
    m = names.length >= 2 ? med(names.map((n) => bandOf[n])) : 0,
    soft = names
      .filter((n) => m > 0 && bandOf[n] < T_NR * m)
      .map((n) => n + " (band ratio " + (bandOf[n] / m).toFixed(2) + " of the strip's median)")
      .concat(
        Object.keys(refOf)
          .filter((n) => refOf[n] < T_REF)
          .map((n) => n + " (" + refOf[n].toFixed(2) + " of its check crop)"),
      );
  $("fadv").textContent =
    "focus watch (advisory, untuned): " +
    names.length +
    " window" +
    (names.length === 1 ? "" : "s") +
    " watched, " +
    (soft.length ? "soft: " + soft.join("; ") : "none soft");
}
// the live edge check (spec 2026-11-16, rule 3): a share window's own
// lines (its part 0, as they come) measured by the engine per 5 mm block
// (the holder mask's long edges, 10-90 % spread) against this holder +
// bucket's history; a block outside its 95 % band warned and marked on
// the strip (a warning only: drift, not its direction). A window that
// ended done: its in-band blocks join the history (the line PUT; the
// strip counted once: edgeStrips). Only a window not done when followed
// (a replay would join twice); one at a time in the engine (the box
// scans one)
function edgeFollow(j, td) {
  if (j.kind !== "share" || j.srv === "done" || !j.bucket || !j.body) return;
  const s = cur;
  let on = 0,
    bad = 0;
  td.on(async (e) => {
    if (s !== cur || bad || (e.p && e.p.crop)) return;
    try {
      if (e.ev === "lines") {
        if (!on) {
          const cal = e.p.cal();
          if (!cal) throw new Error("no calibration before the image");
          if (fmHolder) await ft("focusmapUse", fmHolder, peekOn() ? 1 : 0, fmChecked);
          await ft("edgeBegin", j.bucket, cal, e.p.head, j.body.window.y / 1000, meta || null);
          on = 1;
        }
        edgeSay(j, await ft("edgeLines", e.b));
      } else if (e.ev === "end" && on) {
        edgeSay(j, await ft("edgeEnd"));
        const line = await ft("edgeJoin", edgeStrips.has(s) ? 0 : 1);
        if (line) {
          edgeStrips.add(s);
          await mapPut(line);
        }
      }
    } catch (err) {
      bad = 1;
      fmSay(what(j) + ": edge check: " + err.message + " (not checked)");
    }
  });
}
// the blocks out of band: said and marked (preview lines along: at)
function edgeSay(j, r) {
  for (const b of r.blocks) {
    if (b.verdict !== "out") continue;
    fmSay(
      what(j) +
        ": the holder's edge at " +
        b.mm[0] +
        "-" +
        b.mm[1] +
        " mm is out of its usual sharpness (spread " +
        b.spread.toFixed(1) +
        " um, band " +
        r.low.toFixed(1) +
        "-" +
        r.high.toFixed(1) +
        "): focus may have drifted",
    );
    if (b.at) edgeMarks.push(b.at);
  }
  if (r.blocks.some((b) => b.verdict === "out")) drawMarks();
}
// strip.focus: the holder, whether checked, and what the strip used
// last (spec 9: offset, scale, source, when)
const focusPut = (o) =>
  api(S("strip.focus"), {
    method: "PUT",
    body:
      "holder = " +
      fmHolder +
      "\n" +
      (fmChecked ? "checked = 1\n" : "") +
      (o
        ? "offset = " +
          o.offset +
          "\nscale = " +
          o.scale +
          "\nsource = " +
          o.source +
          "\nwhen = " +
          new Date().toISOString().slice(0, 19) +
          "Z\n"
        : ""),
  });
const todoFrames = () =>
  frames
    .filter(
      (f) =>
        dec[f.n] === "confirmed" &&
        !jobOf(f.n) &&
        !failed.has(f.n) &&
        ((!landed.includes(f.n) && !unfetched.has(f.n)) || rescan.has(f.n)),
    )
    .map((f) => f.n);
// an archive strip's tasks are archive.js's (arcRun): no share window
// from it (archive spec 5), whatever its frames' decisions
const archived = () => info.type === "archive";
// each decision starts the countdown again; at its end the confirmed
// frames not in a task go to the queue. Not while this strip's preview is
// open (its frames still coming): its end starts the countdown
function maybeStart() {
  if (!frames.length || !ctl() || archived()) return;
  if (pvOpen()) return;
  const todo = todoFrames();
  if (!todo.length) return;
  if (!scanPx) return st("no resolution for this strip (strip.scan)", 1);
  clearTimeout(startT);
  $("tt").textContent =
    ([...tk.values()].some((j) => !j.closed && j.kind !== "preview")
      ? "adding "
      : "starting the scan of ") +
    todo.length +
    " frame" +
    (todo.length > 1 ? "s" : "") +
    " …";
  $("toast").hidden = false;
  startT = setTimeout(() => {
    startT = 0;
    $("toast").hidden = true;
    enqueue(todoFrames());
  }, startMs);
}
function cancelStart() {
  if (!startT) return;
  clearTimeout(startT);
  startT = 0;
  $("toast").hidden = true;
  st("scan not started: confirm or skip a frame to start it");
}
// frames -> the queue: one task per window of their plan not yet queued
// or landed (by name); a rescan is planned apart (its own window). Each
// window's focus from strip.focus (ft("tasks"), ft scan --job's rule):
// while a window's crops are out (the peek switch on: a check, or the
// sweep of a holder never measured), the windows after it wait for its
// answer (ft measured one window and carried the rest). One change to
// the queue at a time (bq); a frame no longer confirmed when its turn
// comes stays out
const enqueue = (todo) =>
  (bq = bq
    .then(async () => {
      todo = todo.filter((n) => !jobOf(n) && dec[n] === "confirmed");
      if (!todo.length) return;
      const re = todo.filter((n) => rescan.has(n)),
        add = todo.filter((n) => !rescan.has(n));
      if (re.length) await postPlan(re, 1);
      if (add.length) await postPlan(add, 0);
      jobs();
      drawMarks();
    })
    .catch((e) => st(e.message, 1)));
// frames ns planned (the rest skipped): each frame's depth of field
async function planFor(ns) {
  sortFrames(); // as putJob: one size per frame, by position
  const r = await ft(
    "plan",
    frames.map((f) => (ns.includes(f.n) ? scanPx : 0)),
  );
  // the frames' engine plans the queue's tasks from it
  await ft.on(W, "planLoad", r.text);
  const j = await ft("jobJson", meta),
    ds = {};
  for (const f of j.frames) if (f.group) ds[f.n] = f.dof;
  return ds;
}
// the windows of frames ns as tasks at the queue's tail; a full queue
// (507) keeps the frames back until a task ends
async function postPlan(ns, re) {
  if (archived()) return;
  if (!fmHolder)
    return st(
      "no holder id for this strip: pick it on the landing page (cannot plan)",
      1,
    );
  await ft("focusmapUse", fmHolder, peekOn() ? 1 : 0, fmChecked);
  const ds = await planFor(ns),
    ts = await ft("tasks", cur, "share");
  for (const t of ts) {
    if (sweeping()) return;
    const fr = framesOf(t.name);
    if ([...tk.values()].some((j) => !j.closed && j.name === t.name)) continue;
    let name = t.name;
    if (wins.has(name)) {
      if (!re) continue;
      for (let g = 1; wins.has(name); g++) name = t.name + "_g" + g;
    }
    const body = Object.assign({}, t.task, { name });
    let o;
    try {
      // a retry of a window whose task ended: that task dropped first
      await redo(cur, name);
      o = await post("/api/tasks", body);
    } catch (e) {
      if (!/queue full|too many strips/.test(e.message)) throw e;
      full = 1;
      return st(
        "the queue is full: frame" +
          (ns.length > 1 ? "s " : " ") +
          ns.join(", ") +
          " wait for a task to end",
        1,
      );
    }
    const j = {
      id: o.id,
      kind: "share",
      op: "scan",
      name,
      state: "queued",
      srv: "queued",
      frames: body.frames.slice(),
      body,
      keys: t.keys,
      src: t.source,
      bucket: t.bucket,
      scan: t.scan,
      step: t.step,
      dof: ds[fr[0]] || 0,
      rescan: re,
      sharp: [],
      more: [],
    };
    own(j);
    // strip.focus records what the strip used (spec 9)
    if (t.source === "offset")
      await focusPut({
        offset: t.scan,
        scale: body.window.ppi * body.window.bin,
        source: "offset",
      });
  }
}
// a task this page sent: the event stream may have brought it first
// (without what the page sent): merged there; a sweep already waiting is
// answered now
function own(j) {
  const x = tk.get(j.id);
  if (x) {
    for (const k of ["body", "keys", "dof", "rescan", ...FMK]) x[k] = j[k];
    j = x;
  } else tk.set(j.id, j);
  keep(j);
  if (j.srv === "waiting") answer(j);
  return j;
}
// the focus map's facts of a task the page planned (its answer needs
// them after a reload too)
const FMK = ["src", "bucket", "scan", "step", "swept"];
// what the page sent for a task, kept per tab (a reload answers its
// sweep and cuts its window with them): body, share keys, scores so far,
// when it began to wait, the focus map's facts
const keep = (j) =>
  ss(
    "t:" + cur + ":" + j.name,
    JSON.stringify({
      body: j.body,
      keys: j.keys,
      sharp: j.sharp,
      more: j.more,
      wait: j.wait,
      fm: Object.fromEntries(FMK.map((k) => [k, j[k]])),
    }),
  );
const kept = (name) => {
  try {
    return JSON.parse(ss("t:" + cur + ":" + name) || "null");
  } catch (e) {
    return null;
  }
};
const keysOf = (name) => {
  const j = [...tk.values()].find((x) => x.name === name);
  return (j && j.keys) || (kept(name) || {}).keys || null;
};

// a task's data stream retrying (stream.js): said with a Cancel. Cancel,
// or every retry failing, stops the task as Stop does while the box
// still has it queued, running or waiting, and says so
let dsTick = 0;
const dsTask = (td) => [...tk.values()].find((j) => j.td === td) || null;
function dsShow() {
  const j = [...tk.values()].find((x) => x.td && x.td.retry),
    el = $("dsr"),
    b = $("dsc");
  if (!j || !el) {
    clearInterval(dsTick);
    dsTick = 0;
    if (el) el.hidden = b.hidden = true;
    return;
  }
  const r = j.td.retry,
    left = Math.max(0, Math.ceil((r.at + r.ms - Date.now()) / 1000));
  el.textContent =
    what(j) + ": data stream lost: retry " + r.n + "/" + r.of +
    (left ? " in " + left + " s" : " now");
  el.hidden = b.hidden = false;
  b.onclick = () => SD.cancel(j.td);
  if (!dsTick) dsTick = setInterval(dsShow, 1000);
}
SD.onretry = async (td) => {
  dsShow();
  if (!td.out && !td.cancelled) return;
  const j = dsTask(td);
  if (!j) return;
  const why = td.cancelled ? "data stream cancelled" : td.why;
  if (!/^(queued|running|waiting)$/.test(j.srv)) return st(what(j) + ": " + why, 1);
  try {
    await api("/api/tasks/" + j.id, { method: "DELETE" });
    st(what(j) + ": " + why + ": the task is stopped", 1);
  } catch (e) {
    st(what(j) + ": " + why + "; stopping it failed: " + e.message, 1);
  }
};
// a task of this strip the box works on (or ended, still holding it):
// its data pulled into this browser (stream.js), acked there; the box
// keeps none. The preview feeds the live bar and the stream; a window
// lands once its data came whole, or is said when its stream broke
function pull(j) {
  // an archive task has no data stream (Sancho writes its DNG); a task
  // closed here is handled (a preview pulled again would replay its
  // records into the stream: its frames detected twice)
  if (j.td || j.closed || !ctl() || j.kind === "archive") return j.td;
  const s = cur,
    keep = j.kind === "preview" || j.kind === "share";
  j.td = SD.open({ strip: s, name: j.name, id: j.id, live: 1, keep });
  if (j.kind === "preview") pvFollow(j.td);
  else if (WIN.test(j.name)) {
    const td = j.td;
    edgeFollow(j, td);
    if (j.kind === "share") qsFollow(s, j.name, j.frames, td);
    td.done.then((ok) => {
      if (s !== cur) return;
      if (ok) return land(j.name);
      if (!td.lost) return;
      // the box's stream broke: said, its frames wait (no rescan); a
      // reload, or land, goes on from what came
      for (const x of framesOf(j.name)) unfetched.add(x);
      fe[j.name] = j.name + ": " + td.why;
      fetchBad();
    });
  }
  else if (!keep) j.td.done.then(() => SD.drop(j.td));
  return j.td;
}
// the queue (one event stream: "queue" snapshots, "session" changes, the
// tasks' "line"s): this strip's tasks followed; a sweep waiting answered;
// an ended task's frames that did not land to retry. After a 507 the
// frames wait until a task leaves the queued|running|waiting set (ended
// or dropped: a slot free), not for any snapshot
function watchQ() {
  if (es) es.close();
  const me = (es = new EventSource("/api/tasks/events" + (tok ? "?token=" + tok : "")));
  me.addEventListener("queue", (e) => onQueue(JSON.parse(e.data)));
  me.addEventListener("session", (e) => onSession(JSON.parse(e.data)));
  me.addEventListener("line", (e) => {
    const d = JSON.parse(e.data);
    onLine(d.text, d.id);
  });
  // refused (Sancho holds one controller stream and two viewers': 503)
  // or failed for good: a closed EventSource does not try again by
  // itself, so this does, while it is still the page's
  me.onerror = () => {
    if (me.readyState === EventSource.CLOSED)
      setTimeout(() => es === me && watchQ(), 2e3);
  };
}
// the box's own troubles, on every screen
const warn = (q) =>
  ($("wn").textContent = [
    q.is_park_failed
      ? "the scanner could not park: no task starts until it does (the box tries again every 5 s)"
      : "",
    q.is_ledger_failed ? "the box cannot write its ledger (ledger.txt)" : "",
  ]
    .filter((x) => x)
    .join(" · "));
// a snapshot older than the one handled (review()'s, fetched before the
// stream's newer one came): stale, its states gone by. Another run's
// (Sancho started again: rev from 0, a new boot id) is never stale
function staleQ(q) {
  return q.boot === lastQ.boot && q.rev < lastQ.rev;
}
const onQueue = (q) =>
  (bq = bq
    .then(async () => {
      if (staleQ(q)) return;
      const s = cur,
        top = Math.max(0, ...q.tasks.map((x) => x.id)),
        now = new Set(q.tasks.filter((x) => !ended(x.state)).map((x) => x.id)),
        freed = [...live].some((id) => !now.has(id));
      live = now;
      lastQ = q;
      warn(q);
      if (!s || location.hash.slice(1, 3) !== "s=") return;
      if (!ctl()) return viewerQ(q);
      for (const x of q.tasks) {
        if (x.strip !== s) continue;
        let j = tk.get(x.id);
        if (!j) {
          const k = kept(x.name) || {};
          j = {
            id: x.id,
            kind: x.kind,
            op: x.kind === "preview" ? "preview" : "scan",
            name: x.name,
            state: x.state,
            srv: x.state,
            frames: x.frames,
            body: k.body,
            keys: k.keys,
            sharp: k.sharp || [],
            more: k.more || [],
            wait: k.wait,
          };
          Object.assign(j, k.fm || {});
          tk.set(x.id, j);
          // ended before this page saw it: its frames not landed to retry
          // (a preview this page streams: its end is handled below)
          if (ended(x.state) && !(x.kind === "preview" && sv.live)) {
            j.closed = 1;
            if (x.state !== "done")
              for (const n of x.frames)
                if (!landed.includes(n) && dec[n] === "confirmed")
                  failed.add(n);
            // the job ended (another device took over first): offered
            if (x.reason === "job ended") resumeOffer();
            continue;
          }
        }
        j.srv = x.state;
        j.reason = x.reason;
        j.crops = x.crops;
        // when this page first saw the task wait for these crops (Sancho
        // has no clock to give): its answer timer runs from about then
        if (x.state === "waiting" && (!j.wait || j.wait[0] !== x.crops)) {
          j.wait = [x.crops, Date.now()];
          if (j.body) keep(j);
        }
        // the preview stays running here until its last line is fed
        if (j.kind !== "preview" || !ended(x.state)) j.state = x.state;
        // its data into this browser while the box holds it (before its
        // end is handled: a window lands once its data came)
        if (x.state !== "queued") pull(j);
        if (/running|waiting/.test(x.state)) follow(j);
        if (x.state === "waiting") answer(j);
        // the job ended (another device took over first): its unfinished
        // tasks, written once the scan in flight stopped, offered
        if (x.reason === "job ended" && !j.resumeSeen) {
          j.resumeSeen = 1;
          resumeOffer();
        }
        if (ended(x.state) && !j.closed && !j.ending) {
          j.ending = 1;
          done(j);
        }
      }
      // queued tasks gone from the box (dropped elsewhere); a snapshot
      // older than a task just posted does not list it yet
      for (const [id, j] of tk)
        if (
          j.state === "queued" &&
          id < top &&
          !q.tasks.some((x) => x.id === id)
        )
          tk.delete(id);
      jobs();
      drawMarks();
      if (full && freed) {
        full = 0;
        maybeStart();
      }
    })
    .catch((e) => st(e.message, 1)));
// another page took control: this one watches from now on
function onSession(x) {
  if (!ctl() || x.epoch === epoch) return;
  tok = "";
  ss("tok", "");
  // its pulls stop (it acks no more): the files stay, the controlling
  // page goes on from them (one sync handle a file: a second tab here
  // could not open them while this one holds them)
  for (const j of tk.values())
    if (j.td && j.td.state !== "done") {
      SD.drop(j.td);
      j.td = null;
    }
  if (typeof outSession === "function") outSession();   // rows and SCAN
  $("vw").hidden = false;
  watchQ();
  if (cur && location.hash.slice(1, 3) === "s=")
    review(cur).then(() =>
      st("another device took over the scanner: this page only watches", 1),
    );
}
// a viewer: the strip's tasks and their progress (from the stream's
// lines), never image data
function viewer(q) {
  st("another device controls the scanner: watching (Take over to control it)");
  return onQueue(q);
}
function viewerQ(q) {
  const t = $("jobs");
  t.innerHTML = "<tr><th>Task</th><th>Frames</th><th>State</th></tr>";
  tk.clear();
  task = null;
  for (const x of q.tasks) {
    if (x.strip !== cur) continue;
    const r = t.insertRow();
    r.insertCell().textContent = x.kind + " " + x.name;
    r.insertCell().textContent = x.frames.join(", ");
    r.insertCell().innerHTML = tag(
      x.state,
      x.state + (x.reason ? ": " + x.reason : ""),
    );
    const j = Object.assign({ op: x.kind }, x);
    tk.set(x.id, j);
    if (/running|waiting/.test(x.state)) task = j;
  }
  $("stop").disabled = true;
}

// a task the box works on now: its log, its frames scanning, Stop
function follow(j) {
  if (task !== j) {
    $("log").textContent = "";
    task = j;
    fzReset();
    $("pb").style.width = "0";
  }
  busy(true);
  if (j.kind !== "preview") {
    scanning = new Set(
      j.frames.filter((n) => !landed.includes(n) || rescan.has(n)),
    );
    drawMarks();
  }
}
function busy(b) {
  $("stop").disabled = !b;
  $("again").hidden = true;
}
const what = (j) =>
  j.kind === "preview"
    ? "preview"
    : "frame" + (j.frames.length > 1 ? "s " : " ") + j.frames.join(", ");
const offsetsOf = (j) =>
  j.body && j.body.focus.sweep ? j.body.focus.sweep.concat(j.more || []) : [];
function onLine(t, id) {
  const j = tk.get(id),
    mine = !!j && task === j;
  if (mine) {
    const lg = $("log");
    lg.textContent += t + "\n";
    if (lg.textContent.length > 2e4)
      lg.textContent = lg.textContent.slice(-15e3);
  }
  const w = t.split(" ");
  if (w[0] !== "progress") return;
  // a window lands once its data came (pull)
  if (w[1] === "file") return;
  if (!j || cur !== j.strip && j.strip !== undefined) return;
  if (w[1] === "calibration") {
    // the 200 + 50 calibration lines: no image yet, no live bar
    const [k, n] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / n) * 100).toFixed(1) + "%";
    st(what(j) + " · calibrating · line " + k + "/" + n);
  } else if (w[1] === "lines") {
    const [k, n] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / n) * 100).toFixed(1) + "%";
    st(what(j) + " · line " + k + "/" + n);
    if (j.kind === "preview" && ctl()) liveSize(n);
  } else if (w[1] === "focus") {
    const o = offsetsOf(j)[+w[2] - 1];
    st(
      what(j) +
        " · focusing · crop " +
        w[2] +
        (o === undefined ? "" : " at " + (o > 0 ? "+" : "") + o),
    );
  }
}
let landQ = Promise.resolve();
const land = (n) =>
  (landQ = landQ
    .then(async () => {
      wins.add(n);
      const before = landed.slice(),
        was = new Set(rescan);
      await cut(n);
      const nw = landed.filter(
        (x) => !before.includes(x) || (was.has(x) && !rescan.has(x)),
      );
      for (const x of nw) scanning.delete(x);
      await reprint();
      drawMarks();
      jobs();
      // the selected frame has its window now: display replaces the
      // preview's print; its controls stay, its state and write button move
      if (nw.includes(sel)) {
        stateCtrls(sel);
        redraw();
      }
    })
    .catch((e) => st(e.message, 1)));
// a task's end, once its window landed: its frames that did not land
// (and were not only left unfetched) are to retry. A preview: its
// streamed frames sealed (else the strip from its files); strip.job, if
// held back while the preview ran, written now
async function done(j) {
  const s = cur,
    mine = task === j;
  if (mine) busy(false);
  if (j.srv === "done") $("pb").style.width = "100%";
  if (mine && j.srv === "failed")
    st(what(j) + ": " + (j.reason || "failed") + "; see the log", 1);
  else if (mine && j.srv === "done" && j.kind !== "preview")
    st(what(j) + ": scanned");
  // its data to its end first (a window lands then: pull); a task that
  // did not end done: its pull let go (its file stays)
  if (j.td && j.kind !== "preview") {
    if (j.srv === "done") await j.td.done;
    else if (j.td.state !== "done") SD.drop(j.td);
  }
  await landQ;
  if (s !== cur) return;
  if (j.kind === "preview") {
    await previewDone(j.srv === "done", j);
    maybeStart();
    return;
  }
  j.closed = 1;
  j.state = j.srv;
  for (const n of j.frames) {
    scanning.delete(n);
    if (
      (!landed.includes(n) || rescan.has(n)) &&
      !unfetched.has(n) &&
      dec[n] === "confirmed"
    )
      failed.add(n);
  }
  if (jobDirty) await putJob();
  drawMarks();
  jobs();
  maybeStart();
}

// a sweep task waiting (spec: the page answers it): its new crops
// fetched and scored by the engine (ft's focus bracket, re-expressed),
// the answer sent: an offset (the window scans; then strip.focus, this
// strip's measured focus, and the scores to the ledger), more crops, or
// no peak: the task deleted and said (no fallback to the curve)
async function answer(j) {
  if (j.answering || j.closed || j.answered) return;
  const b = j.body;
  if (!b || !b.focus.sweep)
    return st(
      what(j) +
        ": its focus sweep waits for an answer this page cannot give (the sweep was sent from another page)",
      1,
    );
  if ((j.crops || 0) <= j.sharp.length) return;
  j.answering = 1;
  const s = cur,
    offs = offsetsOf(j),
    win = b.window,
    n = b.focus.sweep.length;
  try {
    await ft("sweepReset");
    fz = [];
    for (const [o, v] of j.sharp) {
      await ft("sweepPoint", o, v == null ? NaN : v);
      fz.push([o, v]);
    }
    // each crop a part of the task's data (stream.js), whole once its
    // lines came
    const td = pull(j);
    for (let k = j.sharp.length + 1; k <= j.crops; k++) {
      const p = td && (await td.part(k)),
        cal = p && p.cal();
      if (s !== cur) return;
      if (!cal)
        throw new Error(j.name + " crop " + k + ": " + ((td && td.why) || "no data"));
      const r = await ft("sweepAdd", offs[k - 1], p.raw, cal, metaOf(p.head), p.faul);
      j.sharp.push([offs[k - 1], r.sharp]);
      fz.push([offs[k - 1], r.sharp]);
      plot();
    }
    keep(j);
    const P = "/api/tasks/" + j.id + "/focus";
    // the pre-scan check (spec 5): judged, never followed up (not a
    // return: the crops that came meanwhile are answered below)
    if (j.src === "check" && !j.swept) await checkAnswer(j, P, win);
    else {
      // "sweep and update" after a check: every crop scored, decided as
      // the 5-crop sweep it became (decision 9)
      const d = await ft("sweepDecide", j.swept ? 5 : n, win.ppi, win.bin);
      if (d.offset != null) {
        // the peak as the holder + bucket's offset before the answer:
        // Sancho holds the line before the window can end the job
        // (decision 14) (a map that refuses it still lets the window
        // scan at its peak)
        if (j.bucket)
          try {
            await mapPut(await ft("focusmapOffset", j.bucket, d.offset, ymd()));
          } catch (e) {
            fmSay(
              what(j) + ": focus map: " + e.message + ": the offset not updated",
            );
          }
        await api(P, { method: "PUT", body: JSON.stringify({ offset: d.offset }) });
        j.answered = 1;
        fmChecked = 1;
        const h = j.dof ? Math.round(j.dof / 2) : 0;
        fzAt = [d.offset, "", h];
        plot();
        st(
          what(j) +
            " · focus " +
            (d.offset > 0 ? "+" : "") +
            d.offset +
            " (" +
            (n < 5 ? "checked" : "measured") +
            ")" +
            (h ? " · DOF ±" + h + " steps" : ""),
        );
        await focusPut({
          offset: d.offset,
          scale: win.ppi * win.bin,
          source: "sweep",
        });
        await stats(j, d.stats);
        await calibCheck(win, 0);
        // the windows held behind this sweep: their offsets now
        enqueue(todoFrames());
      } else if (d.sweep) {
        j.more = j.more.concat(d.sweep);
        keep(j);
        await api(P, { method: "PUT", body: JSON.stringify({ sweep: d.sweep }) });
      } else {
        j.nopeak = 1;
        await stats(j, d.stats);
        await api("/api/tasks/" + j.id, { method: "DELETE" });
        st(
          what(j) +
            ": no focus peak (" +
            d.none +
            "): not scanned; Confirm sends them again",
          1,
        );
        if (d.edge) await calibCheck(win, 1);
      }
    }
  } catch (e) {
    j.nopeak = 1;
    st(what(j) + ": focus: " + e.message + ": not scanned", 1);
    await api("/api/tasks/" + j.id, { method: "DELETE" }).catch(() => {});
  } finally {
    j.answering = 0;
  }
  // the next crops may have come while this answer was on its way
  if (j.srv === "waiting" && !j.closed && !j.answered && !j.nopeak)
    answer(j);
}
// spec 10: "focus calibration required at <scale>" (never blocks):
// edge, a sweep found no peak inside its reach (rule a); else the
// map's median at the bucket is past DOF95 (rule b)
async function calibCheck(win, edge) {
  const c = await ft("focusCalibration", win.ppi, win.bin);
  if (edge)
    fmSay(
      "focus calibration required at " +
        c.bucket +
        ": no peak inside the sweep's reach",
    );
  else if (c.warn)
    fmSay(
      "focus calibration required at " +
        c.bucket +
        ": the map's median offset " +
        c.median +
        " steps is past DOF95 " +
        Math.round(c.dof95),
    );
}
// the out-of-spec choice: "sweep" | "anyway" | "timeout". The box fails
// a waiting task SC_FOCUS_ANSWER_MS (30 s) after it began to wait
// (decision 10): counted from when the page saw j wait, ANSWER_MARGIN_MS
// kept for the answer's way back; nothing left: no dialog, a timeout
const ANSWER_MS = 30000,
  ANSWER_MARGIN_MS = 3000;
const outOfSpec = (q, j) =>
  new Promise((y) => {
    const d = $("fmd"),
      since = j.wait ? j.wait[1] : Date.now();
    let left = Math.floor(
      (ANSWER_MS - ANSWER_MARGIN_MS - (Date.now() - since)) / 1000,
    );
    if (left <= 0) return y("timeout");
    const say = () =>
        ($("fmq").textContent = q + " Choose within " + left + " s."),
      end = (v) => {
        clearInterval(t);
        d.close();
        y(v);
      },
      t = setInterval(() => {
        left--;
        if (left <= 0) end("timeout");
        else say();
      }, 1000);
    say();
    $("fms").onclick = () => end("sweep");
    $("fma").onclick = () => end("anyway");
    d.oncancel = (e) => e.preventDefault();
    d.showModal();
  });
// "sweep and update"'s 5 crops: the check's 3 and one step past each
// end, on the check's grid (decided as one 5-crop sweep, its follow-up
// within Sancho's 8); moved a whole step inward at the sweep's reach
// (ftweb.c sweep_offsets: +-max(4 steps, FT_BRACKET_MAX_STEPS 4000))
const sweep5 = (check, step) => {
  const reach = Math.max(4 * step, 4000);
  let low = Math.min(...check) - step;
  while (low < -reach) low += step;
  while (low + 4 * step > reach) low -= step;
  return [0, 1, 2, 3, 4].map((k) => low + k * step);
};
// the peek answered (spec 2026-11-16, rule 2): in spec, its peak the
// holder + bucket's new offset (PUT) and the window scans at it; out of
// spec, the user picks: "sweep and update" (the 5-crop sweep's offsets
// not yet scanned) or "scan anyway" (the stored offset, unchanged)
async function checkAnswer(j, P, win) {
  const c = await ft("checkDecide", j.scan, win.ppi, win.bin);
  await stats(j, c.stats);
  if (c.in_spec) {
    // the engine rounds the peak (the line: holder scale offset N ...)
    const line = await ft("focusmapCheck", j.bucket, c.peak, ymd());
    await mapPut(line);
    j.scan = +line.split(" ")[3];
    await api(P, { method: "PUT", body: JSON.stringify({ offset: j.scan }) });
    j.answered = 1;
    fmChecked = 1;
    keep(j);
    st(what(j) + " · focus " + (j.scan > 0 ? "+" : "") + j.scan + " (peek, checked)");
    await focusPut({ offset: j.scan, scale: win.ppi * win.bin, source: "check" });
    await calibCheck(win, 0);
    enqueue(todoFrames());
    return;
  }
  const pick_ = await outOfSpec(
    what(j) + ": the focus check is out of spec (" + c.why + ").",
    j,
  );
  if (pick_ === "sweep") {
    const had = offsetsOf(j),
      more = sweep5(had, j.step).filter((o) => !had.includes(o));
    j.swept = 1;
    j.more = j.more.concat(more);
    keep(j);
    await api(P, { method: "PUT", body: JSON.stringify({ sweep: more }) });
    st(what(j) + ": sweeping to update the map");
    return;
  }
  if (pick_ === "anyway") {
    await api(P, { method: "PUT", body: JSON.stringify({ offset: j.scan }) });
    j.answered = 1;
    fmChecked = 1;
    st(
      what(j) +
        " · focus " +
        (j.scan > 0 ? "+" : "") +
        j.scan +
        " (stored offset; the peek was out of spec)",
      1,
    );
    await focusPut({ offset: j.scan, scale: win.ppi * win.bin, source: "offset" });
    enqueue(todoFrames());
    return;
  }
  st(
    what(j) +
      ": no answer within 30 s: the box fails the window (as any unanswered sweep); Confirm sends it again",
    1,
  );
}
// a task's scores on its ledger line (once; held by the box until the
// line is written)
const stats = (j, t) =>
  api("/api/ledger/" + j.id, {
    method: "PUT",
    body: JSON.stringify({ stats: t }),
  }).catch((e) => st("ledger: " + e.message, 1));

// an ended job's tasks (strip.resume, the box's): offered while the
// strip is open; Restart sends them again as they were, then deletes the
// file (the page's to delete)
async function resumeOffer() {
  const t = (await get(S("strip.resume"))) || "",
    ls_ = t.split("\n").filter((l) => l);
  $("rsm").hidden = !ls_.length;
  $("rsm").textContent = "Restart from failed (" + ls_.length + ")";
  $("rsm").onclick = () =>
    (bq = bq
      .then(async () => {
        $("rsm").hidden = true;
        for (const l of ls_) {
          const b = JSON.parse(l),
            o = await redo(cur, b.name).then(() => post("/api/tasks", b)),
            j = {
              id: o.id,
              kind: b.kind,
              op: b.kind === "preview" ? "preview" : "scan",
              name: b.name,
              state: "queued",
              srv: "queued",
              frames: b.frames || [],
              body: b,
              keys: null,
              sharp: [],
              more: [],
            };
          own(j);
          for (const n of j.frames) failed.delete(n);
          if (b.kind === "preview") {
            liveReset();
            await streamStart();
          }
        }
        await api(S("strip.resume"), { method: "DELETE" });
        st("restarted " + ls_.length + " task" + (ls_.length > 1 ? "s" : ""));
        jobs();
        drawMarks();
      })
      .catch((e) => st("restart: " + e.message, 1)));
}

// focus: the crops' sharpness against their offsets and the offset
// taken; a window's peak shaded +-DOF95/2 (its frames' dof, ftw_dof95):
// how far it may drift and stay at >= 95 % sharpness
let fz = [],
  fzAt = null;
function fzReset() {
  fz = [];
  fzAt = null;
  $("fz").hidden = true;
}
function plot() {
  const c = $("fz"),
    d = devicePixelRatio,
    W = 240 * d,
    H = 64 * d,
    P = 8 * d;
  c.hidden = false;
  c.width = W;
  c.height = H;
  const x = c.getContext("2d"),
    h = fzAt ? fzAt[2] : 0,
    os = fz.map((p) => p[0]).concat(fzAt ? [fzAt[0] - h, fzAt[0] + h] : []),
    lo = Math.min(...os) - 250,
    hi = Math.max(...os) + 250,
    ss = fz.map((p) => p[1]),
    a = Math.min(...ss),
    b = Math.max(...ss),
    X = (o) => P + ((o - lo) / (hi - lo)) * (W - 2 * P),
    Y = (v) => H - P - (b > a ? (v - a) / (b - a) : 0.5) * (H - 3 * P);
  x.fillStyle = BED;
  x.fillRect(0, 0, W, H);
  if (h) {
    x.fillStyle = SC.done + "26";
    x.fillRect(X(fzAt[0] - h), P, X(fzAt[0] + h) - X(fzAt[0] - h), H - 2 * P);
  }
  x.lineWidth = d;
  x.strokeStyle = SC.confirmed + "88";
  x.beginPath();
  [...fz]
    .sort((p, q) => p[0] - q[0])
    .forEach((p, i) =>
      i ? x.lineTo(X(p[0]), Y(p[1])) : x.moveTo(X(p[0]), Y(p[1])),
    );
  x.stroke();
  x.fillStyle = SC.confirmed;
  for (const p of fz) {
    x.beginPath();
    x.arc(X(p[0]), Y(p[1]), 2.5 * d, 0, 7);
    x.fill();
  }
  if (fzAt) {
    const m = X(fzAt[0]);
    x.strokeStyle = SC.done;
    x.beginPath();
    x.moveTo(m, P);
    x.lineTo(m, H - P);
    x.stroke();
  }
}

// the share output folder (File System Access; output spec 2 as changed
// 2026-11-15): the JPEG and its .jpg.txt go into a folder the user picks
// once, remembered in IndexedDB, permission asked again per session.
// There is no download and no fallback: a missing API, a refusal or a
// write error is said and returns.
const FOLDER_DB = "scans", FOLDER_STORE = "folders", FOLDER_KEY = "share";
function folderDB() {
  return new Promise((y, n) => {
    const r = indexedDB.open(FOLDER_DB, 1);
    r.onupgradeneeded = () => r.result.createObjectStore(FOLDER_STORE);
    r.onsuccess = () => y(r.result);
    r.onerror = () => n(r.error);
  });
}
function folderGet() {
  return folderDB().then((db) => new Promise((y, n) => {
    const q = db.transaction(FOLDER_STORE, "readonly")
      .objectStore(FOLDER_STORE).get(FOLDER_KEY);
    q.onsuccess = () => y(q.result || null);
    q.onerror = () => n(q.error);
  }));
}
function folderPut(h) {
  return folderDB().then((db) => new Promise((y, n) => {
    const q = db.transaction(FOLDER_STORE, "readwrite")
      .objectStore(FOLDER_STORE).put(h, FOLDER_KEY);
    q.onsuccess = () => y(h);
    q.onerror = () => n(q.error);
  }));
}
const BROWSER_FOLDER =
  "this browser cannot write to a folder: Firefox and iOS have no folder write API — use a connection, or Chrome, Edge, or Chrome on Android";
async function outputFolder() {
  if (typeof showDirectoryPicker !== "function") throw new Error(BROWSER_FOLDER);
  let dir = null;
  try { dir = await folderGet(); } catch (e) {}
  // the picker lives in Output (outQuickPick); a write never opens one
  if (!dir) throw new Error("output folder: choose it again in Output");
  let p = await dir.queryPermission({ mode: "readwrite" });
  if (p !== "granted") p = await dir.requestPermission({ mode: "readwrite" });
  if (p !== "granted") throw new Error("output folder: permission denied");
  return dir;
}
async function outputFolderName() {
  try { const d = await folderGet(); return d ? d.name : ""; } catch (e) { return ""; }
}
// the settings panel's "Choose…": a click's activation is enough
async function chooseOutputFolder() {
  if (typeof showDirectoryPicker !== "function") throw new Error(BROWSER_FOLDER);
  let dir;
  try {
    dir = await showDirectoryPicker({ id: FOLDER_KEY, mode: "readwrite" });
  } catch (e) {
    throw new Error(e.name === "AbortError" ? "output folder: cancelled"
      : "output folder: " + (e.message || e.name));
  }
  try { await folderPut(dir); } catch (e) {}
  return dir.name;
}
async function folderHas(dir, name) {
  try {
    await dir.getFileHandle(name);
    return true;
  } catch (e) {
    if (e.name === "NotFoundError") return false;
    throw e;
  }
}
async function folderName(dir, base) {
  for (let i = 1; i <= 999; i++) {
    const name = i === 1 ? base : base + "_" + i;
    if (!(await folderHas(dir, name + ".jpg")) &&
        !(await folderHas(dir, name + ".jpg.txt"))) return name;
  }
  throw new Error("output folder: too many " + base + " files");
}
// create:true makes the (empty) file before any byte is written: a
// failed or revoked write aborts and its caller removes what it made
async function folderWrite(dir, name, blob, made) {
  let w = null;
  try {
    const f = await dir.getFileHandle(name, { create: true });
    made.push(name);
    w = await f.createWritable();
    await w.write(blob);
    await w.close();
  } catch (e) {
    if (w) {
      try { await w.abort(); } catch (e2) {}
    }
    throw new Error("output folder: " + name + ": " + (e.message || e.name));
  }
}
// the .jpg and its .jpg.txt are one unit: either both stay or neither
async function writeFrame(dir, base, r) {
  const name = await folderName(dir, base), made = [];
  try {
    await folderWrite(dir, name + ".jpg",
      new Blob([r.jpg], { type: "image/jpeg" }), made);
    await folderWrite(dir, name + ".jpg.txt",
      new Blob([r.text], { type: "text/plain" }), made);
  } catch (e) {
    for (const f of made) {
      try { await dir.removeEntry(f); } catch (e2) {}
    }
    throw e;
  }
  return name;
}
// the Write button's destination (Output's quick choice), for its title
function dlWhere() {
  const c = quickConnId() ? quickConn() : null;
  return "write the frame's .jpg and .jpg.txt to " +
    (c ? c.name : ss("oq") === "folder" ? "the output folder"
      : "the destination chosen in Output");
}
// a connection (decision 16): each file relayed through Sancho in
// segments of at most HTTP_BODY_MAX, the first picking the free name
// (_2, ...) the later ones reuse; a failed segment retried after each
// wait (stream.js's SD_RETRY_MS; UP_RETRY: the tests' shorter ones)
// with Cancel. The route answers 502 for the target's failure (fatal:
// 401, 403, 507, no retry) and 409 "busy" while the archive's upload
// holds the connection (retried the same way); any other refusal is
// final. Once an answer is lost (no reply) the retries carry again=1:
// Sancho keeps no state, so it takes a file already holding exactly
// that segment as the lost write (no _2 orphan, no 409 over the
// .jpg.txt itself). UP_SEG: the tests' smaller segments too. resume=tus
// (decision 18): the first answer (a 502 too, once made) gives the
// upload URL (up.url), which the later requests and the retries carry.
const NO_PARTIAL = "file too large for this connection: it lacks partial PUT";
let UP_SEG = 256 * 1024,
  UP_RETRY = null;
// the wait before a retry, said with a countdown; false on Cancel
function upWait(ms, said) {
  return new Promise((y) => {
    const b = $("dlc"),
      t0 = Date.now();
    const tick = () => {
      const left = Math.max(0, Math.ceil((t0 + ms - Date.now()) / 1000));
      st(said + (left ? " in " + left + " s" : " now"), 1);
    };
    const done = (ok) => {
      clearInterval(iv);
      clearTimeout(to);
      b.hidden = true;
      b.onclick = null;
      y(ok);
    };
    const iv = setInterval(tick, 1000),
      to = setTimeout(() => done(true), ms);
    b.hidden = false;
    b.onclick = () => done(false);
    tick();
  });
}
async function upSegment(c, q, body, name, up) {
  const waits = UP_RETRY || SD_RETRY_MS;
  let again = "";
  for (let n = 0; ; n++) {
    let r = null,
      j = {};
    const u = up && up.url ? "&upload=" + encodeURIComponent(up.url) : "";
    try {
      r = await fetch("/api/connections/" + encodeURIComponent(c.id) +
        "/upload" + q + u + again, { method: "POST", headers: H(), body });
      j = await r.json().catch(() => ({}));
    } catch (e) {}
    if (up && j.upload) up.url = j.upload;
    if (r && r.ok) return j;
    if (!r) again = "&again=1";
    const busy = r && r.status === 409 && j.error === "busy";
    const why = !r ? "the scanner did not answer"
      : busy ? "waiting for the archive upload"
      : j.error || r.status + " " + r.statusText;
    if (r && !busy && (r.status !== 502 || j.fatal))
      throw new Error(c.name + ": " + why);
    if (n >= waits.length)
      throw new Error(c.name + ": " + name + ": " + why + ": every retry failed");
    const said = c.name + ": " + name + ": " + why + ": retry " + (n + 1) +
      "/" + waits.length;
    if (!(await upWait(waits[n], said)))
      throw new Error(c.name + ": " + name + ": upload cancelled");
  }
}
// one file; its final name
async function connPut(c, name, bytes, exact) {
  let at = 0;
  const up = { url: "" };
  do {
    const q = "?name=" + encodeURIComponent(name) + "&size=" + bytes.length +
      "&offset=" + at + (exact ? "&exact=1" : "");
    st("writing " + name + " to " + c.name + " (" +
      Math.round(100 * at / bytes.length) + " %) …");
    const j = await upSegment(c, q, bytes.subarray(at, at + UP_SEG), name, up);
    name = j.name;
    at = j.offset;
  } while (at < bytes.length);
  return name;
}
// the .jpg, then its .jpg.txt under the .jpg's final name exactly. The
// route cannot delete, so a .txt failing after its .jpg landed is said
// with the .jpg left there, never as nothing written
async function connWrite(c, base, r) {
  const jpg = new Uint8Array(r.jpg),
    txt = new TextEncoder().encode(r.text);
  if (c.resume === "none" && Math.max(jpg.length, txt.length) > UP_SEG)
    throw new Error(c.name + ": " + NO_PARTIAL);
  const name = await connPut(c, base + ".jpg", jpg, false),
    stem = name.replace(/\.jpg$/, "");
  try {
    await connPut(c, stem + ".jpg.txt", txt, true);
  } catch (e) {
    throw new Error(e.message + " — " + name + " was written without its " +
      ".jpg.txt and stays on " + c.name + " (the scanner cannot delete " +
      "there): remove it by hand or write again");
  }
  return stem;
}
// ------------------------------------------- the quick scan's live JPEGs
// Decision 17 (output spec 2026-11-14): a quick-scan window's frames are
// written at the session's destination while the window scans; no Write
// press. At the window's first image lines each frame not yet written
// gets its free name and its file opened (a folder: createWritable,
// Chrome stages the bytes beside the file and renames on close; a
// connection: the upload route, the header first, then segments of
// UP_SEG with size= on the last; resume=tus: the bytes kept and sent at
// the frame's last row) and an engine handle on the strip lane
// (WS: it holds the streamed preview, the strip's balance). Every window
// line then goes to every open handle, their bytes out in order. A
// frame's last row: its end bytes, the file closed, its .jpg.txt beside
// it. Stop or a failure: a folder's file aborted and removed; a
// connection's partial file stays (Sancho cannot delete there), said by
// name. Per tab (qs:<strip>:<window>) each frame's name and whether it
// is done: a reload skips the frames written and starts the rest again
// from the window's first line (the records replayed from OPFS) under a
// new free name. The review's Write stays the full pipeline (_2).
const qsKey = (s, name) => "qs:" + s + ":" + name;
function qsGet(s, name) {
  try {
    return JSON.parse(ss(qsKey(s, name)) || "{}") || {};
  } catch (e) {
    return {};
  }
}
function qsPut(q) {
  const o = qsGet(q.s, q.name);
  for (const f of q.fs)
    o[f.n] = { name: f.sink ? f.sink.name : "", done: f.done, dead: f.dead ? 1 : 0 };
  ss(qsKey(q.s, q.name), JSON.stringify(o));
}
// the windows being written, by name; each frame's last word (#qsw)
const qsOn = new Map(),
  qsSaid = new Map();
function qsSay(f, m, bad) {
  qsSaid.set(f.n, [m, bad]);
  const el = $("qsw");
  if (!el) return;
  const all = [...qsSaid.values()];
  el.textContent = all.map((x) => x[0]).join(" · ");
  el.classList.toggle("err", all.some((x) => x[1]));
}
// the quick scan's destination this session: {dir} or {c}
async function qsDest() {
  if (quickConnId()) {
    if (!quickConn() && typeof outRefresh === "function") await outRefresh();
    const c = quickConn();
    if (!connOk(c)) throw new Error("connection: choose a tested one in Output");
    if (c.resume === "none") throw new Error(c.name + ": " + QS_NO_PARTIAL);
    return { c };
  }
  if (typeof showDirectoryPicker !== "function") throw new Error(BROWSER_FOLDER);
  if (ss("oq") !== "folder") throw new Error("no quick-scan output chosen in Output");
  return { dir: await outputFolder() };
}
const QS_NO_PARTIAL = "this connection can't take partial uploads; choose another";
// a frame's .jpg in the folder: {name, where, put, close, abort}
async function folderSink(dir, base) {
  const name = await folderName(dir, base),
    file = name + ".jpg",
    said = (e) => new Error("output folder: " + file + ": " + (e.message || e.name));
  let w = null;
  try {
    const fh = await dir.getFileHandle(file, { create: true });
    w = await fh.createWritable();
  } catch (e) {
    await dir.removeEntry(file).catch(() => {});
    throw said(e);
  }
  return {
    name,
    where: dir.name,
    async put(b) {
      try {
        await w.write(b);
      } catch (e) {
        throw said(e);
      }
    },
    async close(text) {
      try {
        await w.close();
      } catch (e) {
        throw said(e);
      }
      w = null;
      const made = [];
      try {
        await folderWrite(dir, name + ".jpg.txt", new Blob([text], { type: "text/plain" }), made);
      } catch (e) {
        for (const f of made) await dir.removeEntry(f).catch(() => {});
        throw new Error(e.message + " — " + file + " is written without it");
      }
    },
    // no file left: the staged bytes dropped, the entry removed
    async abort() {
      if (w) await w.abort().catch(() => {});
      w = null;
      await dir.removeEntry(file).catch(() => {});
    },
  };
}
// a frame's .jpg on a connection, its header sent at once (the free name
// comes back with it); later bytes held to UP_SEG, the last segment with
// size=. The route cannot delete: an aborted file stays
async function connSink(c, base, head) {
  let file = base + ".jpg",
    at = 0,
    held = new Uint8Array(0);
  const send = async (body, last) => {
    const q = "?name=" + encodeURIComponent(file) + "&offset=" + at +
      (last ? "&size=" + (at + body.length) : "");
    const j = await upSegment(c, q, body, file);
    file = j.name;
    at = j.offset;
  };
  await send(head, 0);
  return {
    get name() {
      return file.replace(/\.jpg$/, "");
    },
    where: c.name,
    partial: 1,
    async put(b) {
      const g = new Uint8Array(held.length + b.length);
      g.set(held);
      g.set(b, held.length);
      held = g;
      // at least a byte kept back: the last segment carries the size
      while (held.length > UP_SEG) {
        await send(held.subarray(0, UP_SEG), 0);
        held = held.slice(UP_SEG);
      }
    },
    async close(text) {
      await send(held, 1);
      held = new Uint8Array(0);
      const stem = file.replace(/\.jpg$/, "");
      try {
        await connPut(c, stem + ".jpg.txt", new TextEncoder().encode(text), true);
      } catch (e) {
        throw new Error(e.message + " — " + file + " is written without it");
      }
    },
    async abort() {},
  };
}
// resume=tus (decision 18): the upload is created with its size, so the
// frame's compressed bytes are kept as encoded (a few MB, never the raw
// lines) and sent at its last row, during the scan; then its .jpg.txt.
// Nothing is there before: an abort leaves no file
function tusSink(c, base) {
  let file = base + ".jpg",
    sent = 0;
  const held = [];
  return {
    get name() {
      return file.replace(/\.jpg$/, "");
    },
    where: c.name,
    get partial() {
      return sent;
    },
    async put(b) {
      held.push(b.slice());
    },
    async close(text) {
      const n = held.reduce((k, b) => k + b.length, 0),
        jpg = new Uint8Array(n);
      let at = 0;
      for (const b of held.splice(0)) {
        jpg.set(b, at);
        at += b.length;
      }
      sent = 1;
      file = await connPut(c, file, jpg, false);
      const stem = file.replace(/\.jpg$/, "");
      try {
        await connPut(c, stem + ".jpg.txt", new TextEncoder().encode(text), true);
      } catch (e) {
        throw new Error(e.message + " — " + file + " is written without it");
      }
    },
    async abort() {
      held.length = 0;
    },
  };
}
// the strip lane holds the streamed preview (live, or replayed by load);
// a preview this browser does not hold never comes
async function pvReady(s) {
  for (let i = 0; s === cur && !(pvOk && !sv.live); i++) {
    if (i > 1200) throw new Error("the strip's preview is not in this browser");
    await new Promise((y) => setTimeout(y, 100));
  }
  if (s !== cur) throw new Error("another strip opened");
}
// a window's data followed into its frames' files (frs: its frames).
// The window's lines are kept whole in its part (p.raw, keep: true), so
// a write behind them (a connection's segment in its retry waits, a slow
// disk) holds no copies: the stream's lines only move q.got; one drain
// on the chain feeds what came, QS_FEED bytes at a time, one frame's
// MCU row band in the engine and the segment not yet answered on the
// way out. The data stream is not paused by it: the worker writes and
// acks each record to OPFS on its own, so Sancho's ring and its
// no-reader timeout never wait on a write here
const QS_FEED = 1 << 20;
function qsFollow(s, name, frs, td) {
  if (qsOn.has(name) || !ctl()) return;
  const was = qsGet(s, name),
    // written, or given up (said): not again; one begun: from its start
    todo = frs.filter((n) => !(was[n] && (was[n].done || was[n].dead)));
  if (!todo.length) return;
  const q = { s, name, fs: [], dead: 0, begun: 0, chain: Promise.resolve(),
              p: null, got: 0, fed: 0, draining: 0, halt: 0, jobs: 0 };
  qsOn.set(name, q);
  const run = (f) => {
    q.jobs++;
    q.chain = q.chain
      .then(() => (q.dead ? null : f()))
      .catch((e) => qsFail(q, e.message || String(e)))
      .finally(() => q.jobs--);
  };
  const drain = async () => {
    try {
      if (!q.begun) await qsBegin(q, q.p, todo, was);
      while (!q.dead && !q.halt && q.fed < q.got) {
        const p = q.p,
          n = Math.min(q.got - q.fed, Math.max(1, Math.floor(QS_FEED / p.len)));
        // a copy: the whole raw would go with a view
        const b = p.raw.slice(q.fed * p.len, (q.fed + n) * p.len);
        q.fed += n;
        await qsFeed(q, b);
      }
    } finally {
      q.draining = 0;
    }
  };
  td.on((e) => {
    if (e.p && e.p.crop) return;
    if (e.ev === "lines") {
      q.p = e.p;
      q.got += e.n;
      if (q.draining) return;
      q.draining = 1;
      run(drain);
    } else if (e.ev === "end") run(() => qsEnd(q));
    else if (e.ev === "fail") {
      const m = e.m;
      // the lines behind not fed: the frames go at once
      q.halt = 1;
      q.chain = q.chain.then(() => qsFail(q, m === "closed" ? "stopped" : m));
    }
  });
}
// a strip switch (qsFail) while a frame opens: its handle and file let
// go here, the frame said dropped there
async function qsGone(q, f) {
  if (!q.dead) return 0;
  if (f.h) await wpost(WS, "jpegAbort", [], [f.h]).catch(() => {});
  f.h = 0;
  if (f.sink) await f.sink.abort();
  return 1;
}
async function qsBegin(q, p, todo, was) {
  q.begun = 1;
  const cal = p.cal();
  if (!cal) throw new Error("no calibration before the image");
  dmaxFrom(cal, p.head);
  const fr = framesOf(q.name),
    ks = keysOf(q.name) || (await ft("shareKeys", fr, scanPx)),
    mt = metaOf(p.head) + ks,
    dest = await qsDest();
  await pvReady(q.s);
  for (const n of todo) {
    if (q.dead) return;
    const f = { n, h: 0, sink: null, of: 0, done: 0 };
    q.fs.push(f);
    const r = await wpost(WS, "jpegBegin", [], [n, cal, mt, p.faul, null]),
      head = new Uint8Array(r.jpg);
    f.h = r.handle;
    if (await qsGone(q, f)) return;
    const base = nm[n] || autoName(n);
    if (dest.dir) {
      f.sink = await folderSink(dest.dir, base);
      if (await qsGone(q, f)) return;
      await f.sink.put(head);
      if (await qsGone(q, f)) return;
      // a reload's leftover: the old page's empty entry
      const old = was[n] && was[n].name;
      if (old && old !== f.sink.name)
        try {
          const g = await (await dest.dir.getFileHandle(old + ".jpg")).getFile();
          if (!g.size) await dest.dir.removeEntry(old + ".jpg");
        } catch (e) {}
    } else if (dest.c.resume === "tus") {
      f.sink = tusSink(dest.c, base);
      await f.sink.put(head);
    } else {
      f.sink = await connSink(dest.c, base, head);
      if (await qsGone(q, f)) return;
    }
    qsPut(q);
    qsSay(f, "writing " + f.sink.name + ".jpg 0 %");
  }
}
async function qsFeed(q, b) {
  const open = q.fs.filter((f) => f.h);
  if (!open.length) return;
  const r = await wpost(WS, "jpegFeed", [], [open.map((f) => f.h), b]);
  for (const [i, f] of open.entries()) {
    const o = r.out[i];
    // dropped meanwhile (a strip switch, or a write before it)
    if (f.dead) continue;
    try {
      if (o.err) throw new Error(o.err);
      // the rows still to come before the frame's first: its height
      f.of = Math.max(f.of, o.left);
      if (o.jpg.length) await f.sink.put(o.jpg);
      if (!o.left) await qsClose(q, f);
      else
        qsSay(f, "writing " + f.sink.name + ".jpg " +
          Math.floor((100 * (f.of - o.left)) / f.of) + " %");
    } catch (e) {
      await qsDrop(q, f, e.message || String(e));
    }
  }
}
async function qsClose(q, f) {
  const h = f.h;
  f.h = 0;
  const r = await wpost(WS, "jpegEnd", [], [h]);
  await f.sink.put(new Uint8Array(r.jpg));
  await f.sink.close(r.text);
  f.done = 1;
  qsPut(q);
  qsSay(f, "wrote " + f.sink.name + ".jpg to " + f.sink.where);
}
// one frame let go: its handle, its file (a folder's removed; a
// connection's partial one stays), said
async function qsDrop(q, f, why) {
  if (f.done || f.dead) return;
  f.dead = 1;
  if (f.h) await wpost(WS, "jpegAbort", [], [f.h]).catch(() => {});
  f.h = 0;
  qsPut(q);
  if (!f.sink) return qsSay(f, "frame " + f.n + ": " + why, 1);
  await f.sink.abort();
  qsSay(f, "frame " + f.n + ": " + why + (f.sink.partial
    ? " — the partial " + f.sink.name + ".jpg stays on " + f.sink.where
    : ": " + f.sink.name + ".jpg not kept"), 1);
}
// the window's data ended: a frame still open did not get its last row
async function qsEnd(q) {
  for (const f of q.fs)
    if (f.h) await qsDrop(q, f, "the window ended before its last row");
  qsOn.delete(q.name);
}
async function qsFail(q, why) {
  if (q.dead) return;
  q.dead = 1;
  qsOn.delete(q.name);
  if (!q.fs.length) {
    const el = $("qsw");
    if (el && why !== "stopped") {
      el.textContent = framesOf(q.name).join(", ") + ": not written live: " + why;
      el.classList.add("err");
    }
    return;
  }
  for (const f of q.fs) await qsDrop(q, f, why);
}
// one write at a time: a second tap while one runs would pick the same
// free name and overwrite the first copy
let writing = false;
async function writeToFolder() {
  const n = sel;
  if (writing || !landed.includes(n)) return;
  writing = true;
  $("dl").disabled = true;
  try {
    await writeOnce(n);
  } finally {
    writing = false;
    $("dl").disabled = !landed.includes(sel);
  }
}
async function writeOnce(n) {
  try {
    const file = nm[n] || autoName(n);
    // a connection chosen in Output: Sancho relays the pair
    if (quickConnId()) {
      const c = quickConn();
      if (!connOk(c))
        throw new Error("connection: choose a tested one in Output");
      st("printing frame " + n + " …");
      const r = await ft("jpeg", n);
      const wrote = await connWrite(c, file, r);
      st("wrote " + wrote + ".jpg and " + wrote + ".jpg.txt to " + c.name);
      return;
    }
    // the picker lives in Output; a write only uses the session's choice
    if (typeof showDirectoryPicker === "function") {
      if (ss("oq") !== "folder")
        throw new Error("choose the quick-scan output folder in Output first");
      const dir = await outputFolder();
      st("printing frame " + n + " …");
      const r = await ft("jpeg", n);
      st("writing " + file + " to the output folder …");
      const wrote = await writeFrame(dir, file, r);
      st("wrote " + wrote + ".jpg and " + wrote + ".jpg.txt to the output folder");
      return;
    }
    throw new Error(BROWSER_FOLDER);
  } catch (e) {
    st(e.message, 1);
  }
}

// keymaps: presets matched on the typed character (a key's shifted
// symbol beside it); the same physical block in every preset
const COMMON = {
  arrowleft: "prev",
  arrowright: "next",
  home: "first",
  end: "last",
  enter: "confirm",
  x: "skip",
  backspace: "undo",
  0: "reset",
  escape: "esc",
  "?": "keys",
  "/": "keys",
};
const KEYMAPS = {
  qwerty: {
    q: "d+",
    a: "d-",
    w: "c+",
    s: "c-",
    e: "m+",
    d: "m-",
    r: "y+",
    f: "y-",
    t: "left",
    g: "right",
    n: "name",
    z: "zoom",
    c: "split-here",
    v: "merge-next",
    ctrl: { z: "undo-edit", Z: "redo-edit" },
  },
  dvorak: {
    "'": "d+",
    '"': "d+",
    a: "d-",
    ",": "c+",
    "<": "c+",
    o: "c-",
    ".": "m+",
    ">": "m+",
    e: "m-",
    p: "y+",
    u: "y-",
    y: "left",
    i: "right",
    b: "name",
    f: "zoom",
    j: "split-here",
    k: "merge-next",
    ctrl: { z: "undo-edit", Z: "redo-edit" },
  },
};
const ACT = {
  "c+": "C +",
  "c-": "C −",
  "m+": "M +",
  "m-": "M −",
  "y+": "Y +",
  "y-": "Y −",
  "d+": "D +",
  "d-": "D −",
  left: "turn left",
  right: "turn right",
  name: "edit the name",
  zoom: "zoom 1:1 / fit",
  prev: "previous frame",
  next: "next frame",
  first: "first frame",
  last: "last frame",
  confirm: "confirm, next",
  skip: "skip, next",
  undo: "back to pending",
  reset: "reset C/M/Y/D",
  esc: "close / leave",
  keys: "this keymap",
  "split-here": "split here",
  "merge-next": "merge with next",
  "undo-edit": "undo last edit",
  "redo-edit": "redo",
};
const preset = () => (KEYMAPS[ls("keys")] ? ls("keys") : "qwerty");
// an action's first key in the active preset (its hint beside the control)
function keyFor(a) {
  const p = preset(),
    m = Object.assign({}, COMMON, KEYMAPS[p]),
    k = Object.keys(m).find((x) => m[x] === a) || "";
  if (k) return { arrowleft: "←", arrowright: "→", enter: "Enter" }[k] || k;
  // the preset's Ctrl table: Ctrl+Z, Ctrl+Shift+Z
  const ctrl = KEYMAPS[p].ctrl || {},
    c = Object.keys(ctrl).find((x) => ctrl[x] === a);
  return c
    ? "Ctrl+" + (c !== c.toLowerCase() ? "Shift+" : "") + c.toUpperCase()
    : "";
}
function act(a) {
  const m = a.match(/^([cmyd])([+-])$/);
  if (m) return click("cmyd".indexOf(m[1]), m[2] === "+" ? 1 : -1);
  ({
    prev: () => step(-1),
    next: () => step(1),
    first: () => frames[0] && pick(frames[0].n),
    last: () => frames.length && pick(frames[frames.length - 1].n),
    confirm: () => decide("confirmed"),
    skip: () => decide("skipped"),
    undo: () => decide("pending"),
    reset,
    left: () => turn(-90),
    right: () => turn(90),
    name: () => $("name").focus(),
    zoom: toggleZoom,
    "split-here": splitFrame,
    "merge-next": mergeNext,
    "undo-edit": () => undoEdit(-1),
    "redo-edit": () => undoEdit(1),
    keys: keymap,
    esc: () => {
      if (!$("km").hidden) return keymap();
      if (startT) cancelStart();
    },
  })[a]();
}
function keymap() {
  const k = $("km");
  if (!k.hidden) {
    k.hidden = true;
    return;
  }
  const p = preset(),
    m = Object.assign({}, KEYMAPS[p]),
    rows = [];
  const by = {};
  for (const [key, a] of Object.entries(Object.assign({}, COMMON, m))) {
    // the ctrl table's entries are not plain keys: they are read below
    if (typeof a !== "string") continue;
    (by[a] = by[a] || []).push(
      key.length > 1 ? key[0].toUpperCase() + key.slice(1) : key.toUpperCase(),
    );
  }
  for (const [key, a] of Object.entries(m.ctrl || {}))
    (by[a] = by[a] || []).push(
      "Ctrl+" +
        (key !== key.toLowerCase() ? "Shift+" : "") +
        key.toUpperCase(),
    );
  for (const a of Object.keys(ACT))
    if (by[a])
      rows.push(
        "<tr><td>" +
          by[a]
            .map((x) => "<kbd>" + x.replace(/</g, "&lt;") + "</kbd>")
            .join(" ") +
          "</td><td>" +
          ACT[a] +
          "</td></tr>",
      );
  k.innerHTML =
    '<div class="row"><b>Keys</b><select id="kp" aria-label="Keyboard layout">' +
    Object.keys(KEYMAPS)
      .map(
        (x) => "<option" + (x === p ? " selected" : "") + ">" + x + "</option>",
      )
      .join("") +
    '</select><button id="kx">Close (Esc)</button></div><table>' +
    rows.join("") +
    "</table>";
  $("kp").onchange = () => {
    ls("keys", $("kp").value);
    k.hidden = true;
    keymap();
    if (frame(sel)) keys(kOf(sel));
  };
  $("kx").onclick = keymap;
  k.hidden = false;
}
function onKey(e) {
  if (
    location.hash.slice(1, 3) !== "s=" ||
    $("dlg").open ||
    $("fmd").open
  )
    return;
  const inField = /INPUT|SELECT|TEXTAREA/.test(e.target.tagName);
  // a preset's own Ctrl table, checked before the browser keeps the key:
  // Ctrl-Z inside a field stays the browser's
  if (e.ctrlKey && !e.metaKey && !e.altKey) {
    const t = KEYMAPS[preset()].ctrl || {},
      // some platforms report Ctrl-Shift-Z as "z" with shiftKey
      key = e.shiftKey && e.key.toLowerCase() === "z" ? "Z" : e.key,
      a = inField ? "" : t[key];
    if (!a) return;
    e.preventDefault();
    return act(a);
  }
  if (e.metaKey || e.altKey) return;
  if (e.target === $("name")) {
    if (e.key === "Enter" || e.key === "Escape") {
      setName();
      e.target.blur();
      e.preventDefault();
    }
    return;
  }
  if (/INPUT|SELECT|TEXTAREA/.test(e.target.tagName)) return;
  const k = e.key.length === 1 ? e.key.toLowerCase() : e.key.toLowerCase(),
    a = KEYMAPS[preset()][k] || COMMON[k];
  if (!a) return;
  e.preventDefault();
  act(a);
}
async function toggleZoom() {
  preDrop();
  zoomed = !zoomed;
  $("bw").className = zoomed ? "z" : "";
  $("zm").textContent = zoomed ? "fit" : "1:1";
  bigPrint = null;
  await drawBig();
}

// a click picks the frame under the pointer; a drag on empty film draws
function liveDown(e) {
  const [x, y] = livePos(e),
    f = frameAt(x, y);
  if (f) {
    tapAt = { n: f.n, x };
    return pick(f.n);
  }
  lvDrag = { x0: x, y0: y, x1: x, y1: y, moved: 0 };
  $("live").setPointerCapture(e.pointerId);
}
function liveMove(e) {
  if (!lvDrag) {
    const [x, y] = livePos(e),
      f = frame(sel);
    // the split line follows the pointer over the selected frame
    cutAt = f && y >= f.y && y <= f.y + f.h ? x : 0;
    drawMarks();
    return;
  }
  const [x, y] = livePos(e);
  lvDrag.x1 = x;
  lvDrag.y1 = y;
  lvDrag.moved ||= Math.abs(x - lvDrag.x0) + Math.abs(y - lvDrag.y0) > 4;
  drawMarks();
}
async function liveUp(e) {
  const d = lvDrag;
  lvDrag = null;
  drawMarks();
  if (!d || !d.moved) return;
  const box = [
    Math.min(d.x0, d.x1),
    Math.min(d.y0, d.y1),
    Math.abs(d.x1 - d.x0),
    Math.abs(d.y1 - d.y0),
  ];
  // the add in turn with the other edits: its refusal is doEdit's status
  const r = await doEdit("add", null, () => ft("frameAdd", box, meta));
  if (!r) return;
  await pick(r.n[0]);
  st("frame " + r.n[0] + " drawn: confirm it to scan it");
}
// this strip's undo and redo stacks: one entry per edit, the strip.job text
// and the page's sets before it (Task 19 fills them; the buttons and the
// keys read them from here on)
const UNDO_MAX = 50,
  UNDO_BYTES = 192 * 1024;
let undo = { up: [], re: [] };
// the edit buttons: a frame must be selected; split and merge also need it
// out of an open task; undo and redo need a stack
function editButtons() {
  const f = frame(sel),
    open = !!f && !!jobOf(f.n),
    i = frames.indexOf(f),
    n = frames[i + 1];
  $("sp").disabled = !f || open;
  $("mg").disabled = !f || open || !n || !!jobOf(n.n);
  $("un").disabled = !undo.up.length;
  $("rd").disabled = !undo.re.length;
}
function wire() {
  $("live").onpointerdown = liveDown;
  $("live").onpointermove = liveMove;
  $("live").onpointerup = liveUp;
  $("live").onpointercancel = () => {
    lvDrag = null;
    drawMarks();
  };
  const b = $("big");
  b.onpointerdown = onDown;
  b.onpointermove = onMove;
  b.onpointerup = onUp;
  b.addEventListener("pointermove", (e) => {
    if (drag || !G) return;
    const [px, py] = cpos(e),
      at = toStrip({ x: px, y: py, w: 0, h: 0 });
    cutAt = at.x;
    drawMarks();
  });
  b.onpointercancel = () => {
    drag = null;
    drawBig();
  };
  $("name").onchange = setName;
  $("tl").onclick = () => turn(-90);
  $("tr").onclick = () => turn(90);
  $("zm").onclick = toggleZoom;
  $("prev").onclick = () => step(-1);
  $("next").onclick = () => step(1);
  $("ok").onclick = () => decide("confirmed");
  $("skip").onclick = () => decide("skipped");
  $("sp").onclick = splitFrame;
  $("mg").onclick = mergeNext;
  $("un").onclick = () => undoEdit(-1);
  $("rd").onclick = () => undoEdit(1);
  $("dl").onclick = writeToFolder;
  $("tc").onclick = cancelStart;
  $("clr").onclick = clearQ;
  $("inv").onclick = invToggle;
  $("kh").onclick = (e) => {
    e.preventDefault();
    keymap();
  };
  $("stop").onclick = async () => {
    try {
      await api("/api/tasks/" + task.id, { method: "DELETE" });
      cancelStart();
      st("stopping …");
    } catch (e) {
      st(e.message, 1);
    }
  };
  $("again").onclick = async () => {
    try {
      const old = (await get(S("strip.job"))) || "";
      redetect = isStructural(old) ? old : "";
      await redo(cur, "strip");
      await post("/api/tasks", {
        strip: cur,
        kind: "preview",
        name: "strip",
        then: "wait",
      });
      $("pb").style.width = "0";
      liveReset();
      await streamStart();
    } catch (e) {
      st(e.message, 1);
    }
  };
  addEventListener("keydown", onKey);
  addEventListener("resize", () => {
    drawMarks();
    if (sel && !zoomed) {
      bigPrint = null;
      drawBig();
    }
  });
}
