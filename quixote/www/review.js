// SPDX-License-Identifier: GPL-2.0-or-later
// The review screen (index.html loads it deferred): the live preview bar
// and the strip's frames as the preview arrives (the engine's streaming
// detector seals each frame once the gap after it shows: it can be judged
// at once and is locked from then on), one at a time (a positive of each, its name,
// crop, turn and C/M/Y/D, confirm or skip), the job list (confirmed frames
// go to the box's batch a moment after the last decision; a crop on a
// frame already scanned asks for a rescan), each frame's files written
// into the library while its window scans, and the keymaps (qwerty,
// dvorak). The scan's own record is the library's scans/<id>/scan.json
// (library.js), held here in memory while the scan is open (scan) and
// written whole after each change (scanSave): Sancho keeps none of it.
// Shares index.html's globals ($, ft, api, get, cur, ...). Numbers and
// pixels come from the engine (ftweb.js); this is glue.
"use strict";

// ------------------------------------------- index.html's, not first paint
// (index.html is the first packet: what only the review and later actions
// use lives here; this file runs before DOMContentLoaded, so before route)
async function get(p, bin) {
  const r = await fetch(p, { headers: H() });
  if (!r.ok) return null;
  return bin ? new Uint8Array(await r.arrayBuffer()) : r.text();
}
// a time as scan.json keeps it: local, "YYYY-MM-DDTHH:MM:SS"
function localTime(d) {
  const p = (n) => String(n).padStart(2, "0");
  return d.getFullYear() + "-" + p(d.getMonth() + 1) + "-" + p(d.getDate()) + "T" +
    p(d.getHours()) + ":" + p(d.getMinutes()) + ":" + p(d.getSeconds());
}
// SCAN's new scan: its scan.json (v4, library.js scanCheck) from the
// landing's choices (ppi, the holder picked, the film, the JPEG box) and
// the engine's and Sancho's versions; the rest is filled as it goes
async function scanNew(ppi, holder, stock, jpeg) {
  return {
    schema: SCAN_SCHEMA,
    created: localTime(new Date()),
    versions: { libft: await ft("version"), sancho: (await api("/api/status")).version },
    holder: { choice: holder, type: null, code: null, note: "" },
    ppi,
    jpeg,
    stock,
    look: "",
    proxy: null,
    detected: null,
    job: null,
    focus: null,
    frames: [],
  };
}
// the landing's recent scans (card E), newest first (their names sort by
// date), each its link; at most RECENT_MAX, each scan.json read once
const RECENT_MAX = 12;
async function recentShow() {
  const tb = $("recent"),
    row = (cells) => {
      const r = tb.insertRow();
      for (const c of cells) r.insertCell().append(c);
      return r;
    };
  await libBooted;
  if (!libWritable()) {
    tb.innerHTML = '<tr><td colspan="3" class="note">no library open (card C)</td></tr>';
    return [];
  }
  const s = (await libList(lib.dir)).get("scans"),
    ids = s && s.kind === "directory"
      ? [...(await libList(s))].filter(([, h]) => h.kind === "directory").map(([n]) => n)
      : [];
  ids.sort().reverse();
  tb.innerHTML = "";
  if (!ids.length) tb.innerHTML = '<tr><td colspan="3" class="note">no scans yet</td></tr>';
  for (const id of ids.slice(0, RECENT_MAX)) {
    const a = document.createElement("a"),
      r = await scanRead(id).catch((e) => ({ state: "broken", why: libErr(e) })),
      o = r.scan;
    a.href = "#s=" + encodeURIComponent(id);
    a.textContent = o ? o.created.replace("T", " ") : id;
    if (!o) {
      row([a, r.state + ": " + r.why, ""]);
      continue;
    }
    const em = ems.find((e) => e.id === o.stock);
    row([a, o.holder.type || o.holder.choice, em ? em.name : o.stock]);
  }
  return ids;
}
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
// the tasks of the job this page's take-over ended: they stop on the
// box, so their data is not pulled (a writer for it would only fail
// when they do, and hold up the frames' new task) nor a sweep of theirs
// answered; their frames go on from the scan's record once they end
const tookOver = new Set();
$("tko").onclick = async () => {
  if (
    !confirm(
      "Take over the scanner? The other device's job ends (its finished scans stay).",
    )
  )
    return;
  const open = [...tk.values()].filter(
    (j) => !j.closed && !ended(j.srv || j.state),
  );
  const r = await claim(1);
  if (r !== true) return st("take over: " + r, 1);
  for (const j of open) tookOver.add(j.id);
  booted = null;
  watchQ();
  route();
};
// released when the page goes (refused while a job runs: a reload claims
// it again); the scan's pending save sent on its way first
addEventListener("pagehide", () => {
  scanFlush();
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
// the review's work area (wide screens): the strip bar, the progress,
// the status (a fixed height, its own scroll: words coming and going
// never move the large view) and the large view on the left, the
// frame's panel down the right, all in one screen (--top: where it
// starts, fitWork); the jobs and the log under it. A phone: one column,
// as long as it is
const REVIEW_CSS = `#rv .work{display:grid;grid-template-columns:minmax(0,1fr) 340px;grid-template-rows:auto auto auto minmax(0,1fr);gap:10px 24px;height:calc(100dvh - var(--top,0px) - 14px);min-height:560px;margin-bottom:26px}
.work>.bar{grid-area:1/1}.work>.prog{grid-area:2/1;margin:0;height:14px}.work>.sts{grid-area:3/1;min-width:0;height:88px;overflow:auto}.work>#bw{grid-area:4/1}
.work>aside{grid-area:1/2/5/3;align-self:start;max-height:100%;display:flex;flex-direction:column;padding:30px 10px 10px 14px}.pan{overflow:auto;min-height:0;padding:0 4px 6px 0}
#rv .bar{background:var(--bed);border:var(--b);border-block:12px solid var(--bed2);box-shadow:var(--s);padding:8px 0}
.sw{position:relative}#live{display:block;width:100%;height:auto;max-height:140px;object-fit:contain;cursor:pointer;image-rendering:auto;touch-action:none}
#marks{position:absolute;inset:0;width:100%;height:100%;object-fit:contain;pointer-events:none}
.prog{margin:18px 0 14px;height:26px;border:var(--b);background:var(--plate);overflow:hidden}
.prog div{height:100%;width:0;border-right:var(--b);background:repeating-linear-gradient(-45deg,${SC.scanning} 0 10px,var(--yel) 10px 20px) 0 0/28px 28px;transition:width .3s}
#rv:has(#stop:enabled) #pb{animation:p 1s linear infinite}@keyframes p{to{background-position:28px 0}}
#rv .st{flex:1;min-height:1.4em}
.stop:enabled{background:var(--red);color:#fff}.ok{background:${SC.done}}
#fz{display:block;width:240px;height:64px;border:var(--b)}
${Object.entries(SC)
  .map(([k, c]) => "." + k.split(" ")[0] + "{--c:" + c + "}")
  .join("")}
.tag{display:inline-block;font:700 11px var(--m);background:var(--c,var(--plate));border:2px solid var(--ink);padding:1px 6px;text-transform:uppercase}
#bw{background:var(--bed);border:var(--b);box-shadow:var(--s);overflow:hidden;min-height:0;display:flex;align-items:center;justify-content:center}#bw.z{display:block;overflow:auto}
#big{max-width:100%;vertical-align:top;touch-action:none;flex:none}#bw.z #big{max-width:none}
aside{box-shadow:8px 8px 0 var(--blue);margin:0}aside .row{margin-top:10px}#fds:empty{display:none}#fds{margin:8px 0 0}
.n{display:grid;grid-template-columns:auto minmax(0,1fr);gap:4px 12px;align-items:end;justify-items:start;border-bottom:3px dashed #0003;padding-bottom:8px}#fno{font:900 60px/.9 var(--d);grid-row:span 2}
#rv aside #name{font-size:15px;letter-spacing:.04em;min-height:36px;padding:4px 8px}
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
@media (min-width:701px){#rv aside :is(button,select){min-height:36px}#rv .k button{min-height:34px}#rv aside label{min-height:30px;border:0;gap:6px}#rv aside .row{margin-top:8px;gap:4px 14px}#rv .k{padding:3px 0}#rv .acts button{padding:3px 2px}}
@media (max-width:700px){#rv .work{display:block;height:auto;min-height:0}.work>*{margin-bottom:14px}.work>.prog{margin:18px 0 14px;height:26px}.work>aside{max-height:none}.work>.sts{height:auto;overflow:visible}.pan{overflow:visible}#bw{display:block;text-align:center}#bw.z{max-height:80vh;text-align:left}#toast{left:16px}}`;
const HTML = `<div class="work" id="rvw"><div class="bar"><div class="sw"><canvas id="live" width="1" height="1" aria-label="the strip"></canvas><canvas id="marks" width="1" height="1"></canvas></div></div>
<div class="prog"><div id="pb"></div></div>
<div class="sts"><div class="row"><span class="st" id="rst"></span><span class="note" id="bat"></span><span class="note" id="dsr" role="status" hidden></span><button id="dsc" hidden>Cancel</button><button id="inv" aria-pressed="false" disabled title="the whole strip printed (its own balance, over what has come so far)">Invert</button><button id="clr" hidden>Clear queue</button><button id="alw" hidden>Allow the folder and go on</button><button id="again" hidden>Preview again</button><button id="stop" class="stop" disabled>Stop</button></div>
<div class="note"><span id="gridn"></span></div>
<div class="note" id="qsw" role="status" aria-live="polite"></div>
<canvas id="fz" hidden></canvas></div>
<div id="bw"><canvas id="big" width="0" height="0"></canvas></div>
<aside><h2><em id="ftab">—</em>Frame</h2><div class="pan"><div class="n"><b id="fno">—</b><span id="fst" class="tag"></span><input id="name" aria-label="Frame name" spellcheck="false" autocomplete="off"></div>
<div class="row"><select id="pfilm" aria-label="Film" title="the film stock the strip prints as"></select><select id="ppaper" aria-label="Paper" title="the paper the strip prints on"></select></div>
<div id="keys"></div>
<div class="row"><button id="tl" title="turn left">↺</button><button id="tr" title="turn right">↻</button><button id="zm" title="zoom 1:1 / fit">1:1</button><select id="fppi" aria-label="Frame resolution"></select></div>
<div class="row"><label class="note"><input type="checkbox" id="fpk"> Focus peek</label><label class="note"><input type="checkbox" id="fdust"> Dust removal</label><label class="note"><input type="checkbox" id="fnr"> Noise reduction</label></div>
<p class="note" id="fds" role="status"></p>
<div class="row acts"><button id="prev" aria-label="previous frame">‹<kbd></kbd></button><button id="skip">Skip<kbd></kbd></button><button id="ok" class="ok">Confirm<kbd></kbd></button><button id="next" aria-label="next frame">›<kbd></kbd></button></div>
<div class="row acts"><button id="sp">Split<kbd></kbd></button><button id="mg">Merge<kbd></kbd></button><button id="un">Undo<kbd></kbd></button><button id="rd">Redo<kbd></kbd></button></div>
<p class="note"><a href="#" id="kh">keys (?)</a></p></div></aside></div>
<section><h2><em>J</em>Jobs</h2><table id="jobs"></table></section><div id="fmw" class="note err" style="white-space:pre-line"></div>
<details><summary>Log</summary><pre id="log"></pre></details>
<div id="toast" hidden><span id="tt"></span><button id="tc">Cancel</button></div>
<dialog id="dlg"><p id="dq"></p><div class="row"><button id="dr">Rescan (R)</button><button id="dk">Keep old crop (K)</button><button id="dx">Cancel (Esc)</button></div></dialog>
<div id="km" hidden></div>`;

// ---------------------------------------------------------------- state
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
  pxOf = (n) => resPx.get(ppiOf(n)) || 0;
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

// ---------------------------------------------------------------- the scan
// The open scan (scans/<id>/scan.json, v3: library.js) as this page holds
// it: read once as its review opens (scanOpen), every change made here
// (scanSync takes the page's maps over), written whole by scanSave; every
// read comes from it. null: none open (no library, the scan not in it,
// broken or newer: said, nothing written). scanAt: its id
let scan = null,
  scanAt = "",
  // the scan's read (review(): in flight or done, true once open); a
  // writer pulled meanwhile waits for it
  scanOpened = Promise.resolve(false),
  // the print's film and paper as last read (filmCtrls): the scan's
  // stock and look
  film = null,
  // libft's version (the engine's): a JPEG's recipe (frames[].out.libft)
  ftVersion = "";
// frame n's entry in the scan, made when missing (a frame first sealed,
// drawn or split); scan.frames by number
function scanFrame(n) {
  let e = scan.frames.find((f) => f.n === n);
  if (!e) {
    e = {
      n,
      decision: "pending",
      ppi: null,
      peek: null,
      name: "",
      emulsion: null,
      cmyd: [0, 0, 0, 0],
      rotate: 0,
      dust: false,
      // the noise reduction every JPEG takes (libft ft_share_detail)
      detail: { nr_sensor: 1, nr_chroma: 2, nr_grain: 0, sharpen: 0 },
      focus: null,
      raw: null,
      failed: null,
      out: null,
    };
    scan.frames.push(e);
    scan.frames.sort((a, b) => a.n - b.n);
  }
  return e;
}
// the page's maps into the scan: each frame's decision, resolution,
// peek and dust removal; its name, clicks and turn once the print is read
// here (gen.ok: before, the scan's own stay); the film and paper
function scanSync() {
  for (const f of frames) {
    const e = scanFrame(f.n);
    e.decision = dec[f.n] || "pending";
    e.ppi = ppiOf(f.n) || null;
    e.peek = peekOf(f.n);
    e.dust = dustOf(f.n);
    e.detail = Object.assign({}, nrOf(f.n));
    if (gen.ok) {
      e.name = nm[f.n] || "";
      e.cmyd = kOf(f.n).slice();
      e.rotate = turnOf(f.n);
    }
  }
  if (film) {
    scan.stock = film.emulsion;
    scan.look = film.paper;
  }
}
// a new job's frames are the scan's: an entry of a number the job has
// no more (a merge, a re-detect) goes, unless it holds a file's record
function scanPrune() {
  const ns = new Set(frames.map((f) => f.n));
  scan.frames = scan.frames.filter((e) => ns.has(e.n) || e.raw || e.out || e.failed !== null);
}
// the scan written whole (library.js scanWrite: one chain per scan, the
// object as it is at the write, never over a broken or newer scan.json)
// once SCAN_SAVE_MS pass without another change (a burst of clicks is
// one write); only by the controlling page. -> a promise of true once a
// write holding every change made before the call is through (false:
// none, or it failed: said)
const SCAN_SAVE_MS = 200;
let scanT = 0,
  scanDue = null;
function scanSave() {
  if (!scan || !ctl()) return Promise.resolve(false);
  if (scanDue && scanDue.scan !== scan) scanFlush();
  if (!scanDue) {
    let y;
    scanDue = { id: scanAt, scan, p: new Promise((r) => (y = r)), y };
  }
  clearTimeout(scanT);
  scanT = setTimeout(scanFlush, SCAN_SAVE_MS);
  return scanDue.p;
}
// a pending save now (review(): before another scan opens)
function scanFlush() {
  clearTimeout(scanT);
  const d = scanDue;
  if (!d) return Promise.resolve(true);
  scanDue = null;
  // another page took control meanwhile: its scan.json, not this one's
  if (!ctl()) {
    d.y(false);
    return d.p;
  }
  if (d.scan === scan) scanSync();
  scanWrite(d.id, d.scan).then(
    () => d.y(true),
    (e) => {
      st(e.message, 1);
      d.y(false);
    },
  );
  return d.p;
}
// the scan's scan.json read from the library (after a reload: once the
// library's permission is allowed again, libReady) -> true once open,
// else why said
async function scanOpen(s) {
  await libReady();
  if (s !== cur) return false;
  let r;
  try {
    if (!libWritable()) throw new Error("no library open for writing (card C)");
    if (!ftVersion) ftVersion = await ft("version");
    r = await scanRead(s);
  } catch (e) {
    st("scan " + s + ": " + (e.name === "NotFoundError" ? "not in the library" : libErr(e)), 1);
    return false;
  }
  if (s !== cur) return false;
  if (r.state !== "ok") {
    st("scan " + s + ": " + r.state + ": " + r.why + ": not opened (nothing written)", 1);
    return false;
  }
  scan = r.scan;
  scanAt = s;
  return true;
}
// a frame's clicks and turn as the page holds them (the print: kk,
// turns); the engine is told after, in order
const kOf = (n) => kk[n] || [0, 0, 0, 0],
  turnOf = (n) => turns[n] || 0;
// the engine's print into the page's maps (names, clicks, turns), once
// after it loads; setName, click and turn keep them current. A new gen:
// reads sent before are dropped; no change until it is read (gen.ok),
// none if the read fails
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
        : failed.has(f.n) && dec[f.n] === "confirmed"
          ? "retry"
          : dec[f.n] || "pending";
}
const started = (f) => /queued|scanning|done/.test(stateOf(f));

// ---------------------------------------------------------------- screen
async function review(s) {
  if (!$("live")) {
    const st_ = document.createElement("style");
    st_.textContent = REVIEW_CSS;
    document.head.append(st_);
    $("rv").innerHTML = HTML;
    wire();
  }
  fitWork();
  // the scan's read first in line: a writer pulled from here on waits
  // for it (scanDirs)
  let opened;
  reviewed = "";
  scanOpened = new Promise((y) => (opened = y));
  // the last scan's pending save first (it holds its scan)
  await scanFlush();
  scan = null;
  scanAt = "";
  film = null;
  ledDone.clear();
  ledFailed.clear();
  frames = [];
  // the undo stack is this page's memory only (plan Q3): a scan opened
  // again starts without one
  undo = { up: [], re: [] };
  dec = {};
  fppi = {};
  fpeek = {};
  dusts = {};
  nrs = {};
  landed = [];
  sel = 0;
  kk = {};
  turns = {};
  nm = {};
  gen = { k: {}, t: {} };
  scanning.clear();
  tk.clear();
  failed.clear();
  task = null;
  rescan.clear();
  wins.clear();
  pvOk = 0;
  pvImg = null;
  bigPrint = null;
  bcClear();
  preDrop();
  invReset();
  for (const q of wrOn.values()) wrFail(q, "another scan opened");
  wrSaid.clear();
  wrFin.clear();
  if ($("qsw")) $("qsw").textContent = "";
  sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 };
  waiting = 0;
  jobPut = 0;
  jobDirty = 0;
  gridNote();
  drawMarks();
  $("jobs").innerHTML = "";
  $("fmw").textContent = "";
  edgeMarks.length = 0;
  $("log").textContent = "";
  $("pb").style.width = "0";
  $("again").hidden = true;
  drawBig();
  const touched = qTouch,
    snap = await api("/api/tasks").catch(() => ({ tasks: [] }));
  if (!staleQ(snap)) lastQ = snap;
  if (!ctl()) {
    opened(false);
    return viewer(snap);
  }
  const ok = await scanOpen(s);
  opened(ok);
  if (!ok || s !== cur) return;
  holderSay();
  resPx = new Map();
  try {
    const ps = [...new Set([...PPI, scan.ppi].filter((x) => x > 0))];
    for (const r of await ft("resolutions", ps)) resPx.set(r.ppi, r.px);
  } catch (e) {
    st(e.message, 1);
  }
  await mapBoot().catch((e) => fmSay("focus map: " + e.message));
  // the strip's measured frames (spec 2026-11-25 rules 2, 3): each
  // window's prior and reference are planned from them (scan.focus)
  await ft("focusStripLoad", scan.focus || "");
  if (fm.warn) fmSay(fm.warn);
  // this scan's preview in the queue and not yet taken in by a page (no
  // detected frames in the scan): streamed, the raw read from its start
  // as the live bar reads it; else the scan from its spool and its
  // record. The queue's tasks then follow from the snapshot
  const p = snap.tasks.find((x) => x.strip === s && x.kind === "preview");
  if (p && !scan.detected) {
    liveReset();
    await streamStart();
  } else await load();
  // the queue's tasks from here on; the newest snapshot (one the stream
  // brought meanwhile is newer than review's)
  reviewed = s;
  if (s === cur) await onQueue(staleQ(snap) ? lastQ : snap);
  // not awaited: it may wait for the folder's permission (a click)
  if (s === cur) recoverQueue(s, touched);
}
// a scan label's 32-bit FNV-1a hash, as Sancho's ledger keeps it
// (sc_ledger_hash_label: its UTF-8 bytes)
function fnv1a(s) {
  let h = 0x811c9dc5;
  for (const b of new TextEncoder().encode(s)) h = Math.imul(h ^ b, 0x01000193) >>> 0;
  return h;
}
// Sancho's ledger: its last 4 tasks that ended (RAM only, every scan's)
// -> this scan's, oldest first: [{boot, id, scan, kind, frame, result,
// reason, whole}]; none read: []
async function ledgerOf(s) {
  const h = fnv1a(s),
    l = await api("/api/ledger").catch(() => []);
  return Array.isArray(l) ? l.filter((r) => r.scan === h) : [];
}
// the scan's word on what is left (plan decision U13): confirmed
// frames without a written DNG (frames[].raw), in no task here, not
// being written from a spool and not failed last (frames[].failed:
// those wait on retry), queued again (the countdown) once the library
// may be written (U21). Sancho's ledger says which of this scan's tasks
// ended while the page was away (a reload, another device's take-over;
// its last 4: older ones unknown, the frames not written queued all the
// same): said, and never busy even when a snapshot still lists them.
// t: qTouch when the page came back: the user's own queue actions since
// (Clear, a decision, Stop) win
let qTouch = 0;
async function recoverQueue(s, t = qTouch) {
  if (!ctl() || pvOpen() || t !== qTouch) return;
  // the box asked afresh: the snapshot review() handled may be older
  // than one already in (its tasks not followed here yet)
  const q = await api("/api/tasks").catch(() => null),
    ring = await ledgerOf(s),
    over = new Set(ring.filter((r) => r.boot === (q && q.boot)).map((r) => r.id)),
    busy_ = new Set();
  if (!q || s !== cur || t !== qTouch) return;
  for (const x of q.tasks)
    if (x.strip === s && !ended(x.state) && !over.has(x.id & 0xffff))
      for (const n of x.frames) busy_.add(n);
  for (const w of wrOn.values()) for (const n of w.todo) busy_.add(n);
  awaySay(ring);
  const left = frames
    .filter((f) => dec[f.n] === "confirmed" && !landed.includes(f.n) && !jobOf(f.n) && !busy_.has(f.n))
    .filter((f) => !ledFailed.has(f.n))
    .map((f) => f.n);
  if (!left.length) return;
  await libReady();
  if (s !== cur || t !== qTouch) return;
  for (const n of left) if (!jobOf(n)) failed.delete(n);
  jobs();
  drawMarks();
  maybeStart();
}
// what ended while the page was away, said once per task: the ledger's
// windows whose first frame is not written, of tasks this page did not
// follow to their end (none in its map, or one already ended when it
// first saw it)
const awaySaid = new Set();
function awaySay(recs) {
  const said = recs.filter((r) => {
    const k = taskKey(r.boot, r.id),
      j = r.boot === lastQ.boot ? [...tk.values()].find((x) => (x.id & 0xffff) === r.id) : null;
    if (r.kind !== "share" || landed.includes(r.frame)) return false;
    if (awaySaid.has(k) || (j && !j.seenEnded)) return false;
    awaySaid.add(k);
    return true;
  });
  if (!said.length) return;
  st("while away: " + said.map((r) => "frame " + r.frame + " " + r.result +
    (r.reason ? " (" + r.reason + ")" : "")).join(", "));
}
// work left (confirmed frames without a written DNG) on a scan whose
// preview spool is gone (another browser, storage cleared; plan decision
// U11): its frames from the scan's job as the user left them, the box's
// tasks for it stopped (their spools went too: no per-record resume),
// then the preview scanned again for the screen only (sv.keep: the
// JPEGs' balance stays the scan's, raw/strip.dng); its end queues the
// frames not written (recoverQueue). -> false: no work left (the caller
// offers Preview again)
async function recover(s, job) {
  meta = PVM();
  await edits();
  try {
    await ft("job", job);
    await ft("planLoad", job);
  } catch (e) {
    st("job: " + e.message, 1);
    return false;
  }
  if (s !== cur) return true;
  const fs = (await ft("jobJson", meta)).frames;
  if (!fs.some((f) => dec[f.n] === "confirmed" && !landed.includes(f.n))) return false;
  frames = fs;
  sortFrames();
  jobPut = 1;
  drawStrip();
  jobs();
  const q = await api("/api/tasks").catch(() => ({ tasks: [] }));
  for (const x of q.tasks)
    if (x.strip === s && !ended(x.state)) {
      // held closed here: the queue's snapshots do not follow it
      tk.set(x.id, { id: x.id, kind: x.kind, op: x.kind, name: x.name, frames: x.frames,
                     state: x.state, srv: x.state, closed: 1 });
      await api("/api/tasks/" + x.id, { method: "DELETE" }).catch((e) =>
        st("stop " + x.name + ": " + e.message, 1));
    }
  await libReady();
  if (s !== cur) return true;
  await redo(cur, "strip");
  await post("/api/tasks", { strip: cur, kind: "preview", name: "strip", then: "wait" });
  liveReset();
  await streamStart(job);
  st("going on from the frames not written: the preview first");
  return true;
}
// the scan's film (its print's stock)
const emOf = () =>
  (scan && scan.stock) || (ems.find((e) => e.mode === "negative") || ems[0]).id;

// the standard preview's .txt (a header without the engine's keys)
const PVM = () => "px=" + (lv.px || 666) + "\nx=2\nbin=12\n",
  slideOf = () => filmOf(emOf()) === "slide",
  // a part's .txt (its HEADER, the old .raw.txt's keys): as it is when it
  // has px, x and bin, else after the standard preview's
  metaOf = (t) =>
    t && /^px=/m.test(t) && /^x=/m.test(t) && /^bin=/m.test(t)
      ? t
      : PVM() + (t || "");
// the scan's decisions, settings and print onto the page and the engine:
// the edits find their frames again by number
async function edits() {
  const s = cur;
  if (!scan) return;
  dec = {};
  fppi = {};
  fpeek = {};
  dusts = {};
  nrs = {};
  for (const f of scan.frames) {
    dec[f.n] = f.decision;
    if (f.ppi !== null) fppi[f.n] = f.ppi;
    if (f.peek !== null) fpeek[f.n] = f.peek;
    if (f.dust) dusts[f.n] = true;
    nrs[f.n] = Object.assign({}, f.detail);
  }
  try {
    await printFrom(scan);
  } catch (e) {
    // a stock this engine does not know: its own default negative
    st("print: " + e.message, 1);
    await ft("printNew", (ems.find((x) => x.mode === "negative") || ems[0]).id);
  }
  if (s !== cur) return;
  await printSync();
  await filmCtrls();
}
// the engine's print from the scan: its stock and look, each frame's
// clicks, turn and name (the print setters; no print text is kept)
async function printFrom(sc) {
  await ft("printNew", sc.stock);
  if (sc.look) await ft("printPaper", sc.look);
  for (const f of sc.frames) {
    if (f.cmyd.some((k) => k !== 0)) await ft("clicks", f.n, f.cmyd);
    if (f.rotate) await ft("rotate", f.n, f.rotate);
    if (f.name) await ft("setName", f.n, f.name);
  }
}
// the print's film and paper: the film among the emulsions of the
// scan's own film type (a negative strip never prints as a slide), the
// paper among those that print it ("" = the stock's own print)
let papers = null,
  // the print's film and paper as last read: part of the Invert
  // print's key (a new paper prints the strip again)
  filmKey = "";
async function filmCtrls() {
  let f;
  try {
    papers = papers || (await ft("papers"));
    f = await ft("printFilm");
  } catch (e) {
    st(e.message, 1);
    return;
  }
  filmKey = f.emulsion + "+" + f.paper;
  film = f;
  const em = ems.find((e) => e.id === f.emulsion) || {},
    opt = (v, t, on) => {
      const o = document.createElement("option");
      o.value = v;
      o.textContent = t;
      o.selected = on;
      return o;
    };
  $("pfilm").replaceChildren(
    ...ems
      .filter((e) => e.mode === em.mode)
      .map((e) => opt(e.id, e.name, e.id === f.emulsion)),
  );
  const fit = em.papers ? papers.filter((p) => p.modes.includes(em.mode)) : [];
  $("ppaper").replaceChildren(
    opt("", em.papers ? "The stock's own print" : "No papers for this film", !f.paper),
    ...fit.map((p) => opt(p.id, p.name, p.id === f.paper)),
  );
  $("ppaper").disabled = !fit.length;
}
// a new film or paper: the engine told, the clicks read back (a film
// drops clicks it cannot take), the scan saved, the prints redrawn
async function setFilm(op, id) {
  preDrop();
  try {
    const dropped = await ft(op, id);
    if (op === "printEmulsion" && dropped > 0)
      st(dropped + " frame(s) lost clicks this film cannot take", 1);
  } catch (e) {
    st(e.message, 1);
  }
  await printSync();
  await filmCtrls();
  if (frame(sel)) keys(kOf(sel));
  scanSave();
  drawStrip();
  redraw();
}
// the box's last snapshot: a task still there by name goes on from the
// records this browser holds (stream.js)
let lastQ = { tasks: [] };
// the strip whose review has reset the scan's state and handles its
// queue from here on (review: its snapshot replayed); until then a
// snapshot only becomes lastQ: a task pulled before the reset would be
// let go by it (its writer failed, tk cleared) and not pulled again
let reviewed = "";
const taskOf = (s, name) =>
  lastQ.tasks.find((x) => x.strip === s && x.name === name);
const sdOpen = (s, name) => {
  const t = taskOf(s, name);
  return { strip: s, name, id: t ? t.id : 0, boot: t ? lastQ.boot || 0 : 0, live: 1 };
};
// the scan's preview from this browser's copy (stream.js) -> frames (the
// preview replayed through the streaming detector: the same frames it
// showed), decisions, prints; the frames written from the scan's record.
// None here but the scan has its detected frames: another browser holds
// it, or storage was cleared; with work left it is scanned again
// (recover), else said
async function load() {
  const s = cur;
  const w = await SD.whole(sdOpen(s, "strip"));
  if (s !== cur || !scan) return;
  scanLanded();
  const pj = scan.detected,
    job = scan.job;
  const p = w.p,
    raw = p && p.raw,
    cal = p && p.cal(),
    faul = p && p.faul,
    mt = p && p.head;
  if (!raw || !cal) {
    if (pj && job && (await recover(s, job))) return;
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
  // the scanned windows: their frames not written (the scan's record)
  // written from the window's spool while it is here (rule 6: per record)
  const ws = await winFiles(s);
  if (s !== cur) return;
  for (const [n] of ws) wins.add(n);
  const have = await spoolSweep(s, ws).catch(() => new Set());
  if (s !== cur) return;
  for (const [n, id, b] of ws) if (have.has(n)) spoolWrite(s, n, id, b);
  // the frames from the preview
  drawStrip();
  jobs();
  const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
  if (first) await pick(first.n);
  st("");
}
// a job the user's edits built: a user frame, or a number retired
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
// the scan's job: the page's (it differs from the detected frames): its
// windows (crops) onto the replayed frames; else the page writes it
async function ownJob() {
  const j = scan.job,
    pj = scan.detected;
  if (j && j !== pj)
    try {
      if (isStructural(j)) {
        // the user's frames, cut again from the replayed rows; the plan is
        // the page's (putJob writes the job back, unchanged)
        await ft("framesSet", j);
        frames = (await ft("jobJson", meta)).frames;
        sortFrames();
        await putJob();
        await printSync();
        jobPut = 1;
        return;
      }
      await ft("streamWindows", j);
      await ft("planLoad", j);
      jobPut = 1;
      return;
    } catch (e) {
      st("job: " + e.message, 1);
    }
  await putJob();
}
// the scan's job: its frames planned (ft_share_plan_sizes: skipped 0);
// not while the preview is still coming (its end writes it)
async function putJob() {
  if (!frames.length) return;
  sortFrames(); // the engine's job order: ftw_plan is positional
  if (pvOpen()) {
    jobDirty = 1;
    return;
  }
  const sz = frames.map((f) => (dec[f.n] === "skipped" ? 0 : pxOf(f.n))),
    pk = frames.map((f) => peekOf(f.n));
  if (!sz.some((x) => x > 0)) return;
  try {
    const r = await ft("plan", sz, pk);
    // read back from its text (0.001 mm, as the job keeps it): the
    // queue's tasks as a reload would plan them
    await ft("planLoad", r.text);
    if (!scan) return;
    scan.job = r.text;
    scanPrune();
    scanSave();
    jobPut = 1;
    jobDirty = 0;
  } catch (e) {
    st("job: " + e.message, 1);
  }
}
const gridNote = () =>
  ($("gridn").textContent = sv.grid
    ? "frames from the holder grid (no gap seen between some frames): check their boxes"
    : "");
// the streamed preview: a new scan's frames from nothing; keep (the
// scan's job): for the screen only, the frames stay (recover)
async function streamStart(keep) {
  sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0, live: 1, keep: keep || "" };
  if (!keep) {
    frames = [];
    sel = 0;
  }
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
      // its last use: moved to the worker (transferred), not copied
      await sealed(await ft.t("streamFeed", [b.buffer], b));
    }
  } catch (e) {
    sv.dead = 1;
    st("preview frames: " + e.message, 1);
  }
}
// frames the detector sealed: to the list, judged at once, locked
async function sealed(r) {
  // a preview for the screen only (recover): the detector's frames are
  // not this strip's (the user's stay)
  if (!r || sv.keep) return;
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
// what the preview read off the holder's barcode: its END record's
// holder_code (Sancho reads it, stream.js keeps the text: "770C", "none"
// or "unclear"; none sent: not read, the holder stays as it was),
// decided here from the pick (the engine's ft_decide_holder: for "auto"
// the holder it named; a note when there is something to say: the
// barcode disagrees with the pick, "auto" found none, or named a holder
// not supported yet) into the scan's holder (type, code, note). The
// holder type is the focus map's key: the one named, else the pick;
// "auto" with none named: no key, planning blocked
const holderOf = () =>
  !scan ? "" : scan.holder.type || (scan.holder.choice !== "auto" ? scan.holder.choice : "");
function holderSay() {
  fmHolder = holderOf();
  if (scan && scan.holder.note) st("holder: " + scan.holder.note, 1);
}
async function holderCheck() {
  const s = cur,
    m = ((sv.td && sv.td.end) || "").match(/\bholder_code=(\S+)/);
  if (!m || !scan) return;
  const h = scan.holder;
  let d;
  try {
    d = await ft("holderDecide", h.choice, m[1]);
  } catch (e) {
    return st("holder: " + e.message, 1);
  }
  if (s !== cur || !scan) return;
  h.type = d.type;
  h.code = d.code;
  h.note = d.note;
  holderSay();
  scanSave();
}
// the strip's proxy (plan Q5: the one source of its balance, at scan
// time and at every re-apply) as raw/strip.dng, named in the scan: at
// the preview's end, ended or stopped (a stopped one's from its rows)
const PROXY = "strip.dng";
async function proxyWrite(s) {
  try {
    const d = new Date(),
      p = (x) => String(x).padStart(2, "0"),
      b = await ft("stripProxy",
        "holder=" + holderOf() + " scan=" + s + " emulsion=" + emOf() + " proxy=strip",
        d.getFullYear() + ":" + p(d.getMonth() + 1) + ":" + p(d.getDate()) + " " +
          p(d.getHours()) + ":" + p(d.getMinutes()) + ":" + p(d.getSeconds())),
      dirs = await scanDirs(s);
    // written whole (a failure leaves the one before as it was)
    await libWrite(dirs.raw, PROXY, b);
    if (s !== cur || !scan) return;
    scan.proxy = "raw/" + PROXY;
    scanSave();
  } catch (e) {
    st("raw/" + PROXY + ": " + errText(e), 1);
  }
}
// a preview for the screen only (recover): the scan's own balance kept,
// its raw/strip.dng the engine's proxy again (the re-preview's end made
// one from its own rows); a scan without one keeps the new one
async function proxyKeep(s) {
  if (!scan.proxy) return proxyWrite(s);
  try {
    const d = await scanDirs(s),
      i = scan.proxy.lastIndexOf("/"),
      f = await (await d.raw.getFileHandle(scan.proxy.slice(i + 1))).getFile();
    await ft("proxyLoad", new Uint8Array(await f.arrayBuffer()));
  } catch (e) {
    st(scan.proxy + ": " + libErr(e) + ": the balance is the new preview's", 1);
  }
}
// the preview ended (ok) or stopped: the rest of its lines, the open run
// sealed (ok) or dropped (stopped); the scan's proxy, its detected frames
// (the frames the stream found, ok only) and its job if a frame was
// sealed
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
  if (!sv.begun || lv.bad || sv.dead) {
    end();
    // a screen-only preview that failed: not again by itself
    if (sv.keep) return ($("again").hidden = false), st("preview: not scanned again", 1);
    return load();
  }
  end();
  if (ok)
    await sealed(
      await ft("streamEnd").catch(
        (e) => (st("preview: " + e.message, 1), null),
      ),
    );
  if (ok) await holderCheck();
  if (sv.keep) {
    // the scan's own frames again, cut from the new rows
    if (sv.p) meta = metaOf(sv.p.head);
    try {
      await ft("framesSet", sv.keep);
      frames = (await ft("jobJson", meta)).frames;
      sortFrames();
    } catch (e) {
      st("job: " + e.message, 1);
    }
    // after streamEnd: its proxy replaced by the scan's (streamBegin
    // dropped any loaded before)
    await proxyKeep(s);
    if (s !== cur) return;
    pvImg = copyBar();
    if (sv.td) SD.drop(sv.td);
    if (jobDirty) await putJob();
    drawStrip();
    jobs();
    const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
    if (sel) await redraw();
    else if (first) await pick(first.n);
    await recoverQueue(s);
    return;
  }
  if (ok && redetect) await redetectNow();
  if (sv.p) meta = metaOf(sv.p.head);
  if (ok && frames.length && scan) scan.detected = await ft("jobText");
  await proxyWrite(s);
  if (s !== cur) return;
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
// S5: this scan's spools (stream.js) -> the names still here. Removed:
// those of ended tasks that are not a scanned window (ws) with a frame
// not written (the scan's record: landed); a task the box still works on keeps
// its own (followed from it); the preview's stays. Best effort
async function spoolSweep(s, ws) {
  const dir = await (
      await (await navigator.storage.getDirectory()).getDirectoryHandle("strips")
    ).getDirectoryHandle(encodeURIComponent(s)),
    have = new Set(),
    gone = new Set();
  for await (const f of dir.keys()) {
    const m = decodeURIComponent(f).match(SPOOL_NAME);
    if (!m || m[1] === "strip") continue;
    const t = +m[2] === lastQ.boot && lastQ.tasks.find((x) => x.id === +m[3]),
      w = ws.find(([n, id, b]) => n === m[1] && id === +m[3] && b === +m[2]);
    if ((t && !ended(t.state)) || (w && framesOf(m[1]).some((n) => !landed.includes(n))))
      have.add(m[1]);
    else gone.add(m[1]);
  }
  if (!spoolKeep) for (const n of gone) SD.remove(s, n);
  return have;
}
// a scanned window's frames not written yet, written from its spool here
// (rule 6: recovery per record; boot: the run its task id is of); those
// it cannot write stay to retry
function spoolWrite(s, name, id, boot) {
  const fr = framesOf(name).filter((n) => !landed.includes(n));
  if (!fr.length) return;
  wrFollow(s, name, id, fr, SD.open(Object.assign(sdOpen(s, name), { keep: false })), boot);
  const fin = wrFin.get(wrKey(name, boot, id));
  if (fin)
    fin.then(() => {
      if (s !== cur) return;
      for (const n of fr) if (!landed.includes(n) && dec[n] === "confirmed") failed.add(n);
      drawMarks();
      jobs();
    });
}
// this scan's windows scanned whole, in the order they were scanned
// (their spools' own END, stream.js SD.wholes) -> [[name, task id,
// boot]], a name's last task (this run's first: task ids start at 1 each
// time Sancho starts, so only one run's ids compare)
async function winFiles(s) {
  const at = {},
    rank = ([t, b]) => (b === lastQ.boot ? 2 ** 32 : 0) + t;
  for (const [n, t, b] of await SD.wholes(s).catch(() => []))
    if (WIN.test(n) && !(at[n] && rank(at[n]) > rank([t, b]))) at[n] = [t, b];
  return Object.keys(at)
    .sort((a, b) => rank(at[a]) - rank(at[b]))
    .map((n) => [n, at[n][0], at[n][1]]);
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
// stream's rows: the print's emulsion, the whole strip's own balance,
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
    k = [s, emOf(), filmKey, open ? lv.line : "end"].join("|");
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
  // the strip drawn inside its box (object-fit: contain: a wide bar
  // shows it at its height, centred)
  const c = $("live"),
    r = c.getBoundingClientRect(),
    k = Math.min(r.width / c.width, r.height / c.height),
    x0 = (r.width - c.width * k) / 2,
    y0 = (r.height - c.height * k) / 2;
  return [(e.clientX - r.left - x0) / k, (e.clientY - r.top - y0) / k];
}
const frameAt = (x, y) =>
  frames.find((f) => x >= f.x && x <= f.x + f.w && y >= f.y && y <= f.y + f.h);
// the page's frames in strip order: the engine's job order, so the sizes
// putJob and planFor send positionally land on the right frames
const sortFrames = () => frames.sort((a, b) => a.x - b.x || a.n - b.n);
// one entry: the scan's job text before the edit, and the op, numbers
// and time; the page's own sets are not in it (the rescan set is rebuilt
// from the difference)
async function undoSnap(op, nums) {
  if (!ctl() || !scan) return null;
  const text = scan.job;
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
// the bytes cap keeps the stack's tab memory small)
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
  editButtons();
}
let undoEdit = () => st("undo is not in yet", 1);
// edits, undos and redos one at a time, in the order asked: each one's
// snapshot, engine op, job and undo push are done before the next one
// reads the job
let editQ = Promise.resolve();
function inTurn(fn) {
  const p = editQ.then(fn);
  editQ = p.catch(() => {});
  return p;
}
function undoClear() {
  undo = { up: [], re: [] };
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
// a job text's frames: number -> "type|window|include" (the numbers,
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
  const now = (scan && scan.job) || "";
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
    r = await ft("framesSet", peeksNow(e.text));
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
  editButtons();
  await printSync();
  if (frame(sel)) pick(sel);
  return r;
}
// a job text with each frame's peek as the scan has it (the page's
// peekOf): an undo entry keeps the peek keys of its time, the per-frame
// settings are the scan's and no undo step changes them
const peeksNow = (t) =>
  t
    .split("\n")
    .filter((l) => !/^peek = /.test(l))
    .map((l) => {
      const h = l.match(/^\[frame (\d+)\]$/);
      return h && peekOf(+h[1]) ? l + "\npeek = yes" : l;
    })
    .join("\n");
// the frame whose middle along is nearest f's
const nearest = (f) =>
  frames.reduce((b, o) =>
    Math.abs(o.x + o.w / 2 - f.x - f.w / 2) <
    Math.abs(b.x + b.w / 2 - f.x - f.w / 2)
      ? o
      : b,
  );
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
  await printSync();
  if (moved) pick(sel);
  return r;
}
// a number the edit touched that has been cut already: it needs its own
// window (the queued or done window's data is never cut again for it)
const rescanOf = (touched) => touched.filter((n) => landed.includes(n));
// every op runs through here, in turn: one snapshot before it, one push
// after its job is the scan's.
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
  [n, edge, src, kOf(n).join(" "), turnOf(n), dustOf(n) ? "dust" : "", emOf(), eg].join("|");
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
// frame n's print at edge px along: cached, else printed from the
// preview (no window is kept here); null without it. keep 0: not cached
// (1:1 zoom). The key is taken before the call: the state it was asked for
async function printFor(n, edge, keep = 1) {
  const src = pvOk ? "previewPrint" : "";
  if (!src) return null;
  await pvDust(n);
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
// the preview of a frame with dust removal is cleaned on the GPU (dust.js,
// the preview's 525 ppi) and printed from there: the engine holds the
// cleaned copy (previewDust) until the frame is cut again (previewDusted
// says), so it is cleaned again only then; a frame without prints as
// scanned. One cleaning per frame at a time; one that fails is said once
// (pvDustErr, until the box is ticked again) and the frame prints as
// scanned
const PV_PPI = 525,
  pvDusting = new Map(),
  pvDustErr = new Map();
async function pvDust(n) {
  while (pvDusting.has(n)) await pvDusting.get(n).catch(() => {});
  const want = dustOf(n) && !pvDustErr.has(n),
    has = await ft("previewDusted", n).catch(() => -1);
  if (has < 0 || has === (want ? 1 : 0)) return;
  const job = (async () => {
    if (!want) return ft("previewDust", n, null);
    const fr = await ft("previewFrame", n),
      c = await dustCleaner(fr.columns, fr.count, PV_PPI);
    try {
      const rows = await c.push(fr.rows);
      c.end();
      await ft.t("previewDust", [rows.buffer], n, rows);
    } finally {
      c.free();
    }
  })();
  pvDusting.set(n, job);
  dustSay(n);
  try {
    await job;
  } catch (e) {
    pvDustErr.set(n, e.message);
    st("frame " + n + ": dust removal on the preview: " + e.message, 1);
  } finally {
    pvDusting.delete(n);
    dustSay(n);
  }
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
    CH = Math.round((wideView() ? $("bw").clientHeight : Math.min(innerHeight * 0.66, 640)) * dpr);
  return { V, tw, th, k: Math.min(CW / tw, CH / th) };
}
// the work area in one screen (CSS: wider than a phone): the large view
// fills its bed; a phone's bed is as tall as its print
const wideView = () => !matchMedia("(max-width:700px)").matches;
// the work area's top on the page (--top: its height is the rest of the
// screen), measured again when the header above it changes
function fitWork() {
  const w = $("rvw");
  if (w) w.style.setProperty("--top", Math.round(w.getBoundingClientRect().top + scrollY) + "px");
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
    c.style.width = c.style.height = "";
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
    c.style.height = c.height / dpr + "px";
    c.getContext("2d").drawImage(bigPrint, 0, 0);
    G = null;
    return;
  }
  const I = stripImg(),
    { V, tw, th, k } = viewOf(f, r, I);
  c.width = Math.round(tw * k);
  c.height = Math.round(th * k);
  // its size on screen: the bed's, at most (viewOf fits it)
  c.style.width = c.width / dpr + "px";
  c.style.height = c.height / dpr + "px";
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
// a crop: the job's window, kept (the scan's job); a frame already in a
// scan asks first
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
    scanSave();
  }
  return inTurn(() => cropNow(f, b));
}
// the crop, in turn with the other edits
async function cropNow(f, b) {
  // no job in the scan yet (the live preview writes it at its end): the
  // crop goes on, with no undo entry (the stream's job is not a snapshot)
  const snap = await undoSnap("crop", [f.n]);
  // the engine cuts the frame again; the scan's job keeps the window (at
  // the preview's end while it runs: putJob then)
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
// the selected frame's dust removal said under its boxes: being taken
// off the preview, off (on which GPU; the preview's 525 ppi takes about a
// quarter of the dust's density, the JPEG from its DNG three quarters:
// notes/despeckle-lab/webgpu-check), or why not
function dustSay(n) {
  const el = $("fds");
  if (!el || n !== sel) return;
  const why = pvDustErr.get(n);
  el.classList.toggle("err", !!why);
  el.title = "the preview's 525 ppi takes about a quarter of the dust's density off, " +
    "the JPEG (from its DNG, at its own resolution) about three quarters";
  el.textContent = !frame(n) || !dustOf(n) ? ""
    : why ? "dust removal on the preview: " + why
    : pvDusting.has(n) ? "dust removal: taking it off the preview on the GPU\u2026"
    : !pvOk ? "dust removal: on the JPEG (no preview here)"
    : "dust removal: off the preview" + (dustGpu ? " on " + dustGpu : "");
}
// a frame's dust removal turned on or off: kept (the scan's
// frames[].dust); a frame already written whose JPEG was made the other
// way gets it again (outRender)
function dustSet(n, on) {
  const e = scan && scan.frames.find((x) => x.n === n);
  if (!frame(n) || !scan || !ctl()) {
    frameCtrls(n);
    return;
  }
  if (on) dusts[n] = true;
  else delete dusts[n];
  pvDustErr.delete(n);
  scanSave();
  frameCtrls(n);
  redraw();
  if (e && e.raw && e.out && e.out.dust !== on) outRender(scanAt, n);
}
// a frame's noise reduction turned on or off: kept (the scan's
// frames[].detail); a frame already written whose JPEG was made the
// other way gets it again (outRender)
function nrSet(n, on) {
  const e = scan && scan.frames.find((x) => x.n === n);
  if (!frame(n) || !scan || !ctl()) {
    frameCtrls(n);
    return;
  }
  nrs[n] = Object.assign({}, on ? NR_ON : NR_OFF);
  scanSave();
  frameCtrls(n);
  if (e && e.raw && e.out && !sameDetail(e.out.detail, nrs[n])) outRender(scanAt, n);
}
// frame n's JPEG made again from its DNG with the scan's recipe, its
// dust removal and noise reduction (viewer.js vwRender: one render at a
// time; dust.js on the GPU), once scan.json holds every change made
// before; each step said under the frames (#qsw)
function outRender(id, n) {
  const say = (m, bad) => wrSay(n, "frame " + n + ": " + m, bad);
  say("its JPEG made again (dust removal " + (dustOf(n) ? "on" : "off") + ", noise reduction " +
      (nrOn(n) ? "on" : "off") + "): queued");
  scanSave().then(() => vwRender(id, n, say));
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
// changes to them, per print read, k clicks and t turn); a change made
// while the reads were in flight is newer than their answer, which is
// dropped for that field; an answer for a scan (or a read of the print)
// left behind is dropped; a read that fails sets nothing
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
// the print is read (one made before would overwrite the saved clicks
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
  scanSave();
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
  scanSave();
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
  scanSave();
  drawMarks();
}
async function setName() {
  const n = sel,
    v = $("name").value.trim();
  try {
    await ft("setName", n, v === autoName(n) ? "" : v);
    nm[n] = v === autoName(n) ? "" : v;
    jobs();
    scanSave();
    st("");
  } catch (e) {
    st(e.message, 1);
  }
}
function decide(d) {
  const f = frame(sel);
  if (!f) return;
  qTouch++;
  const j = jobOf(f.n);
  want[f.n] = d;
  if (j && d !== "confirmed" && stateOf(f) !== "done") {
    if (j.state !== "queued") return st(RUN(f), 1);
    return unconfirm(f, j, d);
  }
  if (started(f) && d === "pending")
    return st("frame " + f.n + " is " + stateOf(f) + ": its decision stays", 1);
  // a retry: sent again
  if (d === "confirmed") {
    failed.delete(f.n);
    ledFailed.delete(f.n);
  }
  dec[f.n] = d;
  scanSave();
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
      scanSave();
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
  wakeHold();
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
      qTouch++;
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
// with its end not handled here yet (its window's files being written)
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
// the focus map (Sancho's focusmap.txt, specs 2026-11-14, 2026-11-16
// and 2026-11-25): read once per page; the engine's copy is kept in step
// with every line this page PUTs. fmHolder: this scan's holder type
// (holderOf, "" while "auto" names none; holderSay)
const fm = { ok: 0, warn: "" };
let fmHolder = "";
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
  // keys that are no holder type (an old holder id): kept, never used
  const old = await ft("focusmapUnknown");
  if (old.length)
    fm.warn = "focus map: rows of " + old.join(", ") + " (not a holder type): kept, unused";
  fm.ok = 1;
  if (s && s.state === "missing" && !s.records)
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
          if (fmHolder) await ft("focusmapUse", fmHolder);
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
// rule 7 (spec 2026-11-25): a searched window's own lines over its crop
// band are one more point at the focus it scanned at, at no extra pass:
// with the crops they give the peak, the curve's width and the band's
// in-focus score. Then the holder + bucket's history takes the result
// (PUT), the strip's record its refined focus, and a window off by more
// than DOF95/2 is said soft. Only a window followed from its start
// the crops scored so far into the engine (its search replays them):
// posted at once, the worker takes them in order
const replaySharp = (j) =>
  Promise.all([ft("sweepReset"), ...j.sharp.map(([o, v]) => ft("sweepPoint", o, v == null ? NaN : v))]);
function afterFollow(j, td) {
  if (j.kind !== "share" || j.srv === "done" || j.src !== "search") return;
  if (!j.body || !j.body.focus.crop) return;
  const s = cur,
    win = j.body.window,
    crop = j.body.focus.crop,
    // um to the scan's lines and pixels (25400 um an inch); the colour
    // rows' alignment drops 12 / bin lines: a margin each side
    per = win.ppi / 25400,
    margin = Math.ceil(12 / win.bin) + 1,
    y0 = Math.max(0, Math.floor((crop.y - win.y) * per) - margin),
    ny = Math.ceil(crop.h * per) + 2 * margin,
    x0 = Math.max(0, Math.floor((crop.x - win.x) * per)),
    nx = Math.floor(crop.w * per);
  let seen = 0,
    bad = 0,
    part = null,
    band = null,
    got = 0;
  // the check at the window's end (its band's lines: raw), off the
  // window's listener chain: its file writes go on meanwhile
  const check = async (raw) => {
    const px = +(part.kv.px || 0),
      lines = px ? raw.length / (px * 6) : 0;
    // the band's lines not all there (it reaches past the window):
    // no check, the search's result stored as found
    const r =
      lines < 16 || x0 >= px
        ? { sharp: null }
        : await ft(
            "regionSharp",
            raw,
            part.cal(),
            metaOf(part.head),
            part.faul,
            x0,
            Math.min(nx, px - x0),
          );
    await replaySharp(j);
    const a =
      r.sharp == null
        ? { none: 1 }
        : await ft("searchAfter", win.ppi, win.bin, Math.round(j.found.peak), r.sharp);
    // the window's band unlike the crops (its score under half or over
    // twice their best), or a fit more than 2 DOF95 off the search's
    // own peak: it does not match them and says nothing: kept as found
    const best = Math.max(...j.sharp.map(([, v]) => v || 0)),
      trusted =
        !a.none &&
        a.off <= 2 * a.dof &&
        r.sharp >= best / 2 &&
        r.sharp <= best * 2;
    // the band's in-focus score (rule 3's reference next time): the
    // window's own, measured at the focus, when it was in focus;
    // soft, the fit's top
    const f = trusted
      ? { peak: a.peak, top: a.soft ? a.top : r.sharp, width: a.width || j.found.width, crops: j.found.crops }
      : j.found;
    if (trusted && a.soft)
      fmSay(
        what(j) +
          ": its focus was off by " +
          a.off +
          " steps (more than DOF95/2 = " +
          Math.round(a.dof / 2) +
          "): soft, rescan it",
      );
    await mapPut(
      await ft("focusmapPeak", j.bucket, f.peak, f.crops, Math.abs(f.peak - j.scan), f.width || 0, f.top || 0, ymd()),
    );
    if (j.frame)
      stripFocusPut(await ft("focusStripPut", j.frame, j.band, j.bucket, f.peak, f.top));
  };
  td.on((e) => {
    if (s !== cur || bad || (e.p && e.p.crop)) return;
    if (e.ev === "lines") {
      part = e.p;
      const len = e.b.length / e.n;
      // the lines of this batch inside y0 .. y0 + ny, into one buffer
      const from = Math.max(y0, seen),
        to = Math.min(y0 + ny, seen + e.n);
      if (to > from) {
        if (!band) band = new Uint8Array(ny * len);
        band.set(e.b.subarray((from - seen) * len, (to - seen) * len), got);
        got += (to - from) * len;
      }
      seen += e.n;
    } else if (e.ev === "end" && part && j.found) {
      const raw = band ? band.subarray(0, got) : new Uint8Array(0);
      band = null;
      check(raw).catch((err) => {
        bad = 1;
        fmSay(what(j) + ": focus check after the scan: " + err.message);
      });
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
// the strip's measured frames (spec 2026-11-25 rule 6): the engine's
// text, kept in the scan (scan.focus, scanSync)
function stripFocusPut(text) {
  if (!scan) return;
  scan.focus = text;
  scanSave();
}
// a window's focus as its frames used it (the scan's frames[].focus,
// spec 9): the offset, its scale (ppi x bin), where it came from
// (offset: the prior; search: the crops), the crops' offsets and the
// engine's scores (stats, which may come first)
function focusPut(j, o) {
  if (!scan) return;
  for (const n of j.frames)
    scanFrame(n).focus = { offset: o.offset, scale: o.scale, source: o.source,
                           sweep: offsetsOf(j).slice(), stats: j.stats || "" };
  scanSave();
}
const todoFrames = () =>
  frames
    .filter(
      (f) =>
        dec[f.n] === "confirmed" &&
        !jobOf(f.n) &&
        !failed.has(f.n) &&
        (!landed.includes(f.n) || rescan.has(f.n)),
    )
    .map((f) => f.n);
// each decision starts the countdown again; at its end the confirmed
// frames not in a task go to the queue. Not while this strip's preview is
// open (its frames still coming): its end starts the countdown
function maybeStart() {
  if (!frames.length || !ctl()) return;
  if (pvOpen()) return;
  const todo = todoFrames();
  if (!todo.length) return;
  const nopx = todo.find((n) => !pxOf(n));
  if (nopx) return st("no resolution for frame " + nopx, 1);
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
// window's focus planned by the engine (ft("tasks"), spec 2026-11-25):
// the prior, and a search from it where the frames peek. While a
// window's search runs, the windows after it wait: their prior takes
// its result (the strip's deviation). One change to the queue at a time (bq); a frame
// no longer confirmed when its turn comes stays out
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
    frames.map((f) => (ns.includes(f.n) ? pxOf(f.n) : 0)),
    frames.map((f) => peekOf(f.n)),
  );
  // read back from its text (0.001 mm, as the job keeps it): the
  // queue's tasks as a reload would plan them
  await ft("planLoad", r.text);
  const j = await ft("jobJson", meta),
    ds = {};
  for (const f of j.frames) if (f.group) ds[f.n] = f.dof;
  return ds;
}
// the windows of frames ns as tasks at the queue's tail; a full queue
// (507) keeps the frames back until a task ends
async function postPlan(ns, re) {
  if (!fmHolder)
    return st(
      "pick the holder: " +
        ((scan && scan.holder.note) || "the barcode named none") +
        " (cannot plan)",
      1,
    );
  await ft("focusmapUse", fmHolder);
  const ds = await planFor(ns),
    ts = await ft("tasks", cur);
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
      width: t.width || 0,
      reference: t.reference || 0,
      typical: t.typical || 0,
      lean: t.lean || 1,
      frame: t.frame || 0,
      band: t.band,
      dof: ds[fr[0]] || 0,
      rescan: re,
      sharp: [],
      more: [],
    };
    own(j);
    // rule 9: this holder's history says its frames need no crops here
    if (t.skipped)
      st(
        what(j) +
          " · focus " +
          (t.scan > 0 ? "+" : "") +
          t.scan +
          " from history (the peek is not needed at this resolution)",
      );
    // the scan records what its frames used (spec 9)
    if (t.source === "offset")
      focusPut(j, {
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
const FMK = ["src", "bucket", "scan", "step", "width", "reference",
  "typical", "lean", "frame", "band", "found"];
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

// a task's data stream retrying (stream.js): said with a Cancel. Cancel
// stops the task as Stop does while the box still has it queued, running
// or waiting, and says so. Every retry failing stops nothing: the box
// keeps the task and this browser its spool, so a reload goes on per
// record (spec rule 6, S1); with no reader for 11 min the box fails the
// task itself (SC_DATA_READER_TIMEOUT_MS) and done() takes it from there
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
  if (!td.cancelled)
    return st(what(j) + ": " + why + ": the box keeps the task: reload to go on", 1);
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
// feeds its frames' files (wrFollow)
function pull(j) {
  // a task closed here is handled (a preview pulled again would replay
  // its records into the stream: its frames detected twice)
  if (j.td || j.closed || !ctl()) return j.td;
  const s = cur,
    // a window's lines go to the writer from the spool, not kept (rule 6)
    keep = j.kind === "preview";
  j.td = SD.open({ strip: s, name: j.name, id: j.id, boot: lastQ.boot || 0, live: 1, keep });
  if (j.kind === "preview") pvFollow(j.td);
  else if (WIN.test(j.name)) {
    const td = j.td;
    edgeFollow(j, td);
    afterFollow(j, td);
    // its frames' files, written as the lines come (a stream lost:
    // they fail, said there)
    if (j.kind === "share") wrFollow(s, j.name, j.id, j.frames, td);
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
      // Sancho started again (another boot id): its task ids start at 1
      // again, so the old run's tasks leave (their spools stay: their
      // files name the run)
      if (lastQ.boot !== undefined && q.boot !== lastQ.boot) newRun();
      const s = cur,
        top = Math.max(0, ...q.tasks.map((x) => x.id)),
        now = new Set(q.tasks.filter((x) => !ended(x.state)).map((x) => x.id)),
        freed = [...live].some((id) => !now.has(id));
      live = now;
      lastQ = q;
      warn(q);
      if (!s || location.hash.slice(1, 3) !== "s=") return;
      if (!ctl()) return viewerQ(q);
      if (reviewed !== s) return;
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
            j.seenEnded = 1;
            if (x.state !== "done")
              for (const n of x.frames)
                if (!landed.includes(n) && dec[n] === "confirmed")
                  failed.add(n);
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
        // end is handled: its frames' files written as it comes)
        if (x.state !== "queued" && !tookOver.has(j.id)) pull(j);
        if (/running|waiting/.test(x.state) && !j.closed) follow(j);
        if (x.state === "waiting" && !tookOver.has(j.id)) answer(j);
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
// the page's tasks of an earlier run let go: their pulls stopped (Sancho
// holds none of their records now)
function newRun() {
  for (const j of tk.values()) if (j.td && j.td.state !== "done") SD.drop(j.td);
  tk.clear();
  live = new Set();
}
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
// Screen Wake Lock (one-scan-path rule 5): held while this strip has a
// task queued, running or waiting here, as a video site holds it; a
// sleeping device stops the scan. Lost when the tab hides: asked again
// when it shows. No API or refused: said once, the scan goes on (plan
// decisions 14, U18)
let wakeLock = null,
  wakeSaid = 0;
async function wakeHold() {
  const want =
    ctl() &&
    [...tk.values()].some((j) => !j.closed && /queued|running|waiting/.test(j.srv));
  if (!want) {
    if (wakeLock) wakeLock.release().catch(() => {});
    wakeLock = null;
    return;
  }
  if (wakeLock || document.visibilityState !== "visible") return;
  // a placeholder while asked: one request at a time
  wakeLock = { release: async () => {} };
  try {
    if (!("wakeLock" in navigator)) throw new Error("no Screen Wake Lock in this browser");
    const l = await navigator.wakeLock.request("screen");
    l.addEventListener("release", () => wakeLock === l && (wakeLock = null));
    wakeLock = l;
    // the scan ended while it was asked
    wakeHold();
  } catch (e) {
    wakeLock = null;
    if (!wakeSaid) fmSay("keep this device awake: a sleeping device stops the scan (" + (e.message || e) + ")");
    wakeSaid = 1;
  }
}
document.addEventListener("visibilitychange", wakeHold);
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
  // a window's files are the page's (pull)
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
    // the box's n counts the holder barcode's lead: only until the
    // header's lines (the image's) came
    if (j.kind === "preview" && ctl() && !(sv.p && sv.p.lines)) liveSize(n);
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
// a task's end, once its window's writer is through: its frames not
// written are to retry. A preview: its streamed frames sealed (else the
// scan from its spool); the scan's job, if held back while the preview ran,
// written now
async function done(j) {
  const s = cur,
    mine = task === j;
  if (mine) busy(false);
  if (j.srv === "done") $("pb").style.width = "100%";
  if (mine && j.srv === "failed")
    st(what(j) + ": " + (j.reason || "failed") + "; see the log", 1);
  else if (mine && j.srv === "done" && j.kind !== "preview")
    st(what(j) + ": scanned");
  // its data to its end first; a task that did not end done: its pull
  // let go (its file stays)
  if (j.td && j.kind !== "preview") {
    if (j.srv === "done") await j.td.done;
    else if (j.td.state !== "done") SD.drop(j.td);
  }
  // its writer through its frames (the folder may lag the scan: the
  // spool's backlog)
  const wk = wrKey(j.name, lastQ.boot, j.id);
  if (wrFin.has(wk)) await wrFin.get(wk);
  // a short scan: its frames aborted (wrFail), its spool gone (S4)
  if (j.td && j.kind !== "preview" && j.srv !== "done" && !spoolKeep)
    SD.remove(s, j.name);
  if (s !== cur) return;
  if (j.srv === "done" && WIN.test(j.name)) wins.add(j.name);
  if (j.kind === "preview") {
    await previewDone(j.srv === "done", j);
    maybeStart();
    return;
  }
  j.closed = 1;
  j.state = j.srv;
  for (const n of j.frames) {
    scanning.delete(n);
    if ((!landed.includes(n) || rescan.has(n)) && dec[n] === "confirmed")
      failed.add(n);
  }
  if (jobDirty) await putJob();
  drawMarks();
  jobs();
  // the job ended by a take-over (this page's): its frames not written
  // go on from here (the scan's record, plan decision U13)
  if (j.reason === "job ended") await recoverQueue(s);
  else maybeStart();
}

// a sweep task waiting (spec: the page answers it): its new crops
// fetched and scored by the engine (ft's focus bracket, re-expressed),
// the answer sent: an offset (the window scans; then its frames' focus
// in the scan, with the scores), more crops, or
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
    win = b.window;
  try {
    await replaySharp(j);
    fz = j.sharp.slice();
    // each crop a part of the task's data (stream.js), whole once its
    // lines came
    const td = pull(j);
    for (let k = j.sharp.length + 1; k <= j.crops; k++) {
      // (a crop after the first: crop 1's calibration, stream.js)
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
    // the focus search (spec 2026-11-25): the crops so far decide the
    // next crop, the focus, or none; never a question
    const d = await ft(
      "searchDecide",
      win.ppi,
      win.bin,
      j.scan,
      j.width,
      j.reference,
      j.typical,
      j.lean,
    );
    if (d.next != null) {
      j.more = j.more.concat([d.next]);
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify({ sweep: [d.next] }) });
    } else if (d.peak != null) {
      const offset = Math.round(d.peak);
      j.found = { peak: d.peak, top: d.top, width: d.width, crops: d.crops };
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify({ offset }) });
      // this frame's result before the windows after it plan their prior
      // from it (rule 2); the window's own lines refine it (rule 7)
      if (j.frame)
        stripFocusPut(await ft("focusStripPut", j.frame, j.band, j.bucket, d.peak, d.top));
      j.answered = 1;
      const h = j.dof ? Math.round(j.dof / 2) : 0;
      fzAt = [offset, "", h];
      plot();
      st(
        what(j) +
          " · focus " +
          (offset > 0 ? "+" : "") +
          offset +
          " (" +
          d.crops +
          " crop" +
          (d.crops > 1 ? "s" : "") +
          ")" +
          (h ? " · DOF ±" + h + " steps" : ""),
      );
      stats(j, d.stats);
      focusPut(j, { offset, scale: win.ppi * win.bin, source: "search" });
      await calibCheck(win, 0);
      // the windows held behind this search: their prior now
      enqueue(todoFrames());
    } else {
      j.nopeak = 1;
      stats(j, d.stats);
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
// a task's scores (the engine's search stats): onto its frames'
// focus in the scan once they have one (focusPut takes them then; a
// window with no peak keeps none)
function stats(j, t) {
  j.stats = t || "";
  if (!scan) return;
  for (const n of j.frames) {
    const e = scan.frames.find((f) => f.n === n);
    if (e && e.focus) e.focus.stats = j.stats;
  }
  scanSave();
}

// focus: the crops' sharpness against their offsets and the offset
// taken; a window's peak shaded +-DOF95/2 (its frames' dof, ftw_job_json):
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

// the library's files (File System Access; one-scan-path rule 7): each
// frame's files go into the library the user picks once in card C
// (library.js keeps the folder, its permission and its state). There is
// no download and no fallback: a missing API, a refusal or a write error
// is said and returns.
async function folderHas(dir, name) {
  try {
    await dir.getFileHandle(name);
    return true;
  } catch (e) {
    if (e.name === "NotFoundError") return false;
    throw e;
  }
}
// ------------------------------------------- each frame's files, live
// One scan path (spec 2026-11-17): a window's frames are written into
// the scan's folder in the library while it scans: raw/NN.dng always
// (the raw negative) and, when the scan's JPEG box is on (scan.json jpeg;
// the same box, so the same pixel size), out/NN.jpg with its thumb in
// out/thumbs/NN.jpg (plan Q8; the print's text is the JPEG's comment, no
// file beside it). At the window's first image lines each frame not yet
// written gets its free name (NN, else NN_2 ...: all its files one name)
// and its files opened (createWritable: Chrome stages the bytes and
// renames on close), with an engine handle per file (the JPEG needs the
// strip's balance: the engine holds its proxy). The window's lines are
// not kept here (rule 6): the worker's spool (stream.js) hands them over
// in blocks of tab memory (SD.feed), oldest first; one drain on the chain
// feeds them, QS_FEED bytes at a time, to every open handle at once
// (feed), the bytes out in order, and returns each block once its bytes
// are in the writables (SD.ret). The worker acks each record once in its
// spool: a library slower than the stream only grows the backlog, and
// only a backlog at its cap holds the acks (the scanner waits, said). A
// file's last row: it is closed and recorded in the scan (frames[].raw:
// the DNG's size and SHA-256, the task; frames[].out: the JPEG, its thumb
// and the recipe it was printed with). A scan that ends short, a Stop, a
// failure: the frame's open files aborted and removed, nothing left (rule
// 9), frames[].failed. The scan's raw records say which frames a task
// wrote (ledDone): a reload skips those and starts the rest again from
// the window's first line (the records replayed from the spool). A
// task's own: a later task of the same frames (a rescan) writes anew,
// and its older files go once the new ones are in scan.json (plan Q6).
// the windows being written, by name@task; each frame's last word (#qsw)
const wrOn = new Map(),
  wrSaid = new Map();
function wrSay(n, m, bad) {
  wrSaid.set(n, [m, bad]);
  wrShow();
}
// the frames' words, then each writing window's spool backlog (MB, and
// seconds at the library's rate so far); a full spool: the scanner waits
function wrShow() {
  const el = $("qsw");
  if (!el) return;
  const all = [...wrSaid.values()];
  for (const q of wrOn.values()) {
    const sp = q.td.spool;
    if (!sp || (!sp.b && !sp.full)) continue;
    const secs = q.t0 && q.wb ? sp.b / (q.wb / Math.max(1, Date.now() - q.t0)) / 1000 : 0;
    all.push([
      q.name + ": spool " + Math.round(sp.b / 1048576) + " MB" +
        (secs ? ", " + Math.ceil(secs) + " s to the folder" : "") +
        (sp.full ? ": spool full, the scanner waits on the folder" : ""),
      0,
    ]);
  }
  el.textContent = all.map((x) => x[0]).join(" · ");
  el.classList.toggle("err", all.some((x) => x[1]));
}
SD.onspool = wrShow;
// the scan's folders in the library: {raw, out, thumbs} (scans/<id>/raw,
// out, out/thumbs; out/ is a cache, made again when missing; the scan's
// own folder is SCAN's, never made here: one removed is gone). The
// library is card C's, open and writable (after a reload: once its
// permission is allowed again, libReady), the scan open on this page
async function scanDirs(s) {
  if (typeof showDirectoryPicker !== "function") throw new Error(LIB_NO_API);
  await libReady();
  if (!outReady()) throw new Error("no library open for writing (card C)");
  await scanOpened;
  if (!scan || scanAt !== s) throw new Error("scan " + s + " is not open on this page");
  try {
    const d = await (await lib.dir.getDirectoryHandle("scans")).getDirectoryHandle(s),
      out = await d.getDirectoryHandle("out", { create: true });
    return {
      raw: await d.getDirectoryHandle("raw", { create: true }),
      out,
      thumbs: await out.getDirectoryHandle("thumbs", { create: true }),
    };
  } catch (e) {
    throw new Error("library: scans/" + s + ": " + libErr(e), { cause: e });
  }
}
// a frame's free base name: NN, else NN_2, NN_3 ... free in raw/ (its
// DNG) and, with the JPEG box, in out/ and out/thumbs/ (its files keep
// one name)
async function frameBase(d, n, jpg) {
  const at = jpg ? [[d.raw, ".dng"], [d.out, ".jpg"], [d.thumbs, ".jpg"]] : [[d.raw, ".dng"]];
  for (let i = 1; i <= 999; i++) {
    const b = NN(n) + (i === 1 ? "" : "_" + i);
    let taken = false;
    for (const [dir, x] of at) {
      await emptyGone(dir, b + x);
      if (await folderHas(dir, b + x)) taken = true;
    }
    if (!taken) return b;
  }
  throw new Error("library: too many " + NN(n) + " files");
}
// a reload's leftover: the old page's empty entry (a file written is
// never empty)
async function emptyGone(dir, name) {
  try {
    const g = await (await dir.getFileHandle(name)).getFile();
    if (!g.size) await dir.removeEntry(name);
  } catch (e) {
    // no such file: nothing to drop
  }
}
// a file the scan named and names no more (a rescan's newer one is in
// scan.json now: plan Q6), removed; best effort
function scanGone(d, path) {
  const i = path.lastIndexOf("/"),
    dir = { raw: d.raw, out: d.out, "out/thumbs": d.thumbs }[path.slice(0, i)];
  if (dir) dir.removeEntry(path.slice(i + 1)).catch(() => {});
}
// one file in dir being written: {file, bytes, put, close, abort}; its
// entry made at once (create), its bytes staged until close; abort
// drops them and removes the entry: nothing left
async function fileSink(dir, file) {
  const refused = (e) => new Error("library: " + file + ": " + (e.message || e.name));
  let w = null,
    bytes = 0;
  try {
    const fh = await dir.getFileHandle(file, { create: true });
    w = await fh.createWritable();
  } catch (e) {
    await dir.removeEntry(file).catch(() => {});
    throw refused(e);
  }
  return {
    file,
    get bytes() {
      return bytes;
    },
    async put(b) {
      try {
        await w.write(b);
        bytes += b.length;
      } catch (e) {
        throw refused(e);
      }
    },
    async close() {
      try {
        await w.close();
      } catch (e) {
        throw refused(e);
      }
      w = null;
    },
    async abort() {
      if (w) await w.abort().catch(() => {});
      w = null;
      await dir.removeEntry(file).catch(() => {});
    },
  };
}
// the DNG's ImageDescription (plan decision U4) and DateTime (local)
function dngText(s, n, kv) {
  const d = new Date(),
    p = (x) => String(x).padStart(2, "0");
  return {
    description:
      "holder=" + holderOf() +
      " ppi=" + (kv.ppi || "") + " bin=" + (kv.bin || "") + " scan=" + s +
      " emulsion=" + emOf() + " frame=" + n,
    date:
      d.getFullYear() + ":" + p(d.getMonth() + 1) + ":" + p(d.getDate()) + " " +
      p(d.getHours()) + ":" + p(d.getMinutes()) + ":" + p(d.getSeconds()),
  };
}
// the scan's JPEG box (scan.json jpeg, as SCAN made it; plan decision U5)
const jpegOn = () => !!scan && scan.jpeg;
// a thumb's long side in px (plan Q8: one with every JPEG, the viewer's)
const THUMB_EDGE = 512;
const errText = (e) => (e && e.message) || String(e);
// the scan's written frames (frames[].raw: landed; by the task that
// wrote each, ledDone, keyed boot.id) and those whose last DNG failed
// (frames[].failed: on retry while still confirmed, ledFailed:
// recoverQueue does not queue them); one with neither (a scan cut off)
// is queued again
const ledDone = new Map(),
  ledFailed = new Set();
const taskKey = (boot, id) => (boot || 0) + "." + id;
function ledgerDone(key, n) {
  if (!ledDone.has(key)) ledDone.set(key, new Set());
  ledDone.get(key).add(n);
}
function scanLanded() {
  ledDone.clear();
  ledFailed.clear();
  landed = [];
  for (const f of scan.frames) {
    if (f.raw) ledgerDone(taskKey(f.raw.boot, f.raw.task), f.n);
    if (f.failed !== null) {
      ledFailed.add(f.n);
      failed.add(f.n);
    } else if (f.raw) landed.push(f.n);
  }
  landed.sort((a, b) => a - b);
}
// a frame's DNG failed (dropped, or its window's data failed before it
// opened): frames[].failed in the writer's own scan (q.s; none once
// another opened), the frame on retry (an older raw stays)
function scanFailed(q, n, why) {
  if (!scan || scanAt !== q.s) return;
  scanFrame(n).failed = String(why || "failed");
  scanSave();
}
// the engine holds the streamed preview (live, or replayed by load);
// a preview this browser does not hold never comes
async function pvReady(s) {
  for (let i = 0; s === cur && !(pvOk && !sv.live); i++) {
    if (i > 1200) throw new Error("the scan's preview is not in this browser");
    await new Promise((y) => setTimeout(y, 100));
  }
  if (s !== cur) throw new Error("another scan opened");
}
// a window's data followed into its frames' files (frs: its frames), fed
// from the spool's blocks (see above)
const QS_FEED = 1 << 20;
// a window's writer done with its frames: wrKey -> a promise of 1 once
// each frame it opened is closed (written or failed). spoolKeep: the
// tests' (record checks): no spool removed
const wrFin = new Map(),
  // a writer's key: its window's name and task (run.id)
  wrKey = (name, boot, id) => name + "@" + taskKey(boot, id);
let spoolKeep = 0;
// boot: the run task id is of (a spool from before Sancho started again:
// its own; else this run's)
function wrFollow(s, name, id, frs, td, boot = lastQ.boot || 0) {
  const k = wrKey(name, boot, id);
  if (wrOn.has(k) || !ctl()) return;
  // written by this task (the scan's record): not again; one begun: from
  // its start (wrBegin asks again once the scan is read)
  const was = ledDone.get(taskKey(boot, id)) || new Set(),
    todo = frs.filter((n) => !was.has(n));
  if (!todo.length) return;
  const q = { s, name, id, boot, k, td, p: null, dir: null, fs: [], dead: 0, begun: 0, chain: Promise.resolve(),
              blks: [], at: 0, last: 0, ended: 0, draining: 0, halt: 0,
              wb: 0, t0: 0, fin: null, n: todo.length, todo, short: 0 };
  wrFin.set(k, new Promise((y) => (q.fin = y)));
  wrOn.set(k, q);
  const run = (f) => {
    q.chain = q.chain
      .then(() => (q.dead ? null : f()))
      .catch((e) => wrFail(q, errText(e)));
  };
  const drain = async () => {
    try {
      // the window's part, held here: a drop (SD.drop) empties td.parts
      // before its failure reaches this writer
      if (!q.p) q.p = td.parts[0];
      if (q.blks.length && !q.begun) await wrBegin(q, q.p);
      if (!q.t0) q.t0 = Date.now();
      while (!q.dead && !q.halt && q.blks.length) {
        const p = q.p,
          b = q.blks[0],
          // a copy: the whole block would go with a view
          c = b.slice(q.at, q.at + Math.max(1, Math.floor(QS_FEED / p.len)) * p.len);
        q.at += c.length;
        await wrFeed(q, c);
        q.wb += c.length;
        if (q.at < b.length) continue;
        q.blks.shift();
        q.at = 0;
        SD.ret(td, b.length);
      }
      // the data's end and its last block fed: the frames close
      if (q.ended && q.last && !q.blks.length && !q.dead && !q.halt) await wrEnd(q);
    } finally {
      q.draining = 0;
    }
  };
  const kick = () => {
    if (q.draining) return;
    q.draining = 1;
    run(drain);
  };
  td.on((e) => {
    if (e.p && e.p.crop) return;
    if (e.ev === "blk") {
      q.blks.push(e.b);
      kick();
    } else if (e.ev === "blkEnd") {
      q.last = 1;
      kick();
    } else if (e.ev === "end") {
      q.ended = 1;
      kick();
    } else if (e.ev === "fail") {
      const m = e.m;
      q.short = m !== "closed";
      // the lines behind not fed: the frames go at once
      q.halt = 1;
      q.blks = [];
      q.chain = q.chain.then(() => wrFail(q, m === "closed" ? "stopped" : m));
    }
  });
  SD.feed(td, 1);
}
// a scan switch (wrFail) while a frame opens: its handles and files
// let go here, the frame said dropped there
async function wrGone(q, f) {
  if (!q.dead) return 0;
  await wrLetGo(f);
  return 1;
}
// a frame's handles aborted and its files removed (nothing left)
async function wrLetGo(f) {
  for (const [x, op] of [[f.dng, "dngAbort"], [f.jpg, "jpegAbort"]]) {
    if (!x) continue;
    if (x.h) await ft(op, x.h).catch(() => {});
    x.h = 0;
    if (x.sink) await x.sink.abort();
  }
}
async function wrBegin(q, p) {
  q.begun = 1;
  const cal = p.cal();
  if (!cal) throw new Error("no calibration before the image");
  dmaxFrom(cal, p.head);
  const fr = framesOf(q.name),
    ks = keysOf(q.name) || (await ft("shareKeys", fr, pxOf(fr[0]))),
    mt = metaOf(p.head) + ks;
  q.dir = await scanDirs(q.s);
  // the scan is read by now: its frames this task wrote already left out
  const was = ledDone.get(taskKey(q.boot, q.id)) || new Set();
  q.todo = q.todo.filter((n) => !was.has(n));
  q.n = q.todo.length;
  const jpg = jpegOn();
  if (jpg) await pvReady(q.s);
  for (const n of q.todo) {
    if (q.dead) return;
    const f = { n, base: "", dng: null, jpg: null, of: 0, done: 0, dead: 0, why: "", recipe: null };
    q.fs.push(f);
    f.base = await frameBase(q.dir, n, jpg);
    const t = dngText(q.s, n, p.kv),
      d = await ft("dngBegin", n, cal, mt, p.faul, t.description, t.date);
    f.dng = { h: d.handle, sink: null, done: 0 };
    if (await wrGone(q, f)) return;
    f.dng.sink = await fileSink(q.dir.raw, f.base + ".dng");
    if (await wrGone(q, f)) return;
    await f.dng.sink.put(new Uint8Array(d.head));
    if (jpg) {
      // the recipe it prints with (frames[].out), as the handle takes it:
      // never dust removal (it needs the whole DNG: outRender, once done)
      f.recipe = { libft: ftVersion, stock: film ? film.emulsion : scan.stock,
                   look: film ? film.paper : scan.look, cmyd: kOf(n).slice(), rotate: turnOf(n),
                   dust: false, detail: Object.assign({}, nrOf(n)) };
      // its noise reduction, the frame's own
      await ft("detail", n, nrOf(n));
      const r = await ft("jpegBegin", n, cal, mt, p.faul, null, THUMB_EDGE);
      f.jpg = { h: r.handle, sink: null, done: 0, out: null };
      if (await wrGone(q, f)) return;
      f.jpg.sink = await fileSink(q.dir.out, f.base + ".jpg");
      if (await wrGone(q, f)) return;
      await f.jpg.sink.put(new Uint8Array(r.jpg));
    }
    wrSay(n, "writing " + q.s + "/raw/" + f.base + ".dng 0 %");
  }
}
// one chunk of window lines to every open handle; each file's bytes out
async function wrFeed(q, b) {
  const open = q.fs.filter((f) => !f.dead && f.dng && (f.dng.h || (f.jpg && f.jpg.h)));
  if (!open.length) return;
  const ds = open.filter((f) => f.dng.h),
    js = open.filter((f) => f.jpg && f.jpg.h),
    r = await ft("feed", ds.map((f) => f.dng.h), js.map((f) => f.jpg.h), b);
  for (const f of open) {
    // dropped meanwhile (a scan switch)
    if (f.dead) continue;
    const di = ds.indexOf(f),
      ji = js.indexOf(f);
    if (di >= 0)
      try {
        const d = r.dng[di];
        if (d.err) throw new Error(d.err);
        // the rows still to come before the frame's first: its height
        f.of = Math.max(f.of, d.left);
        if (d.bytes.length) await f.dng.sink.put(d.bytes);
        if (!d.left) await wrDngClose(q, f);
      } catch (e) {
        await wrDrop(q, f, errText(e));
        continue;
      }
    if (ji >= 0 && f.jpg.h)
      try {
        const o = r.jpeg[ji];
        if (o.err) throw new Error(o.err);
        if (o.jpg.length) await f.jpg.sink.put(o.jpg);
        if (!o.left) await wrJpegClose(q, f);
      } catch (e) {
        await wrJpegDrop(q, f, errText(e));
      }
    if (f.dng.done && !(f.jpg && f.jpg.h)) wrDone(q, f);
    else if (!f.dng.done)
      wrSay(f.n, "writing " + q.s + "/raw/" + f.base + ".dng " +
        Math.floor((100 * (f.of - r.dng[di].left)) / f.of) + " %");
  }
}
// a frame's DNG at its last row: closed, its size checked against the
// engine's count of every byte it gave (the file whole), recorded in the
// scan with its SHA-256 (frames[].raw: the frame is written)
async function wrDngClose(q, f) {
  const h = f.dng.h;
  f.dng.h = 0;
  const d = await ft("dngEnd", h);
  if (d.bytes !== f.dng.sink.bytes)
    throw new Error("library: " + f.base + ".dng: " + f.dng.sink.bytes +
                    " bytes written, the engine gave " + d.bytes);
  await f.dng.sink.close();
  f.dng.done = 1;
  if (!scan || scanAt !== q.s) return;
  const e = scanFrame(f.n),
    old = e.raw,
    raw = { file: "raw/" + f.base + ".dng", bytes: d.bytes, sha256: d.sha256,
            task: q.id, boot: q.boot };
  e.raw = raw;
  e.failed = null;
  ledgerDone(taskKey(raw.boot, raw.task), f.n);
  // a rescan's older DNG goes once scan.json names the new one (Q6)
  const dir = q.dir;
  scanSave().then((ok) => ok && old && old.file !== raw.file && scanGone(dir, old.file));
}
// a frame's JPEG at its last row: closed, its thumb written whole beside
// it (out/thumbs); a thumb that fails takes the JPEG with it (the viewer
// shows a JPEG with its thumb), said. Recorded once the frame is done
async function wrJpegClose(q, f) {
  const x = f.jpg,
    h = x.h;
  x.h = 0;
  const r = await ft("jpegEnd", h);
  await x.sink.put(new Uint8Array(r.jpg));
  await x.sink.close();
  x.done = 1;
  try {
    if (!r.thumb) throw new Error("the engine made none");
    await libWrite(q.dir.thumbs, f.base + ".jpg", r.thumb);
  } catch (e) {
    await q.dir.thumbs.removeEntry(f.base + ".jpg").catch(() => {});
    await q.dir.out.removeEntry(f.base + ".jpg").catch(() => {});
    x.done = 0;
    x.dead = 1;
    f.why = "thumb: " + libErr(e) + ": out/" + f.base + ".jpg not kept";
    return;
  }
  x.out = Object.assign({ file: "out/" + f.base + ".jpg", thumb: "out/thumbs/" + f.base + ".jpg" },
                        f.recipe);
}
// a frame's JPEG failed on its own: its file removed, said; the DNG goes
// on (plan decision U15)
async function wrJpegDrop(q, f, why) {
  const x = f.jpg;
  if (!x || x.done || x.dead) return;
  x.dead = 1;
  if (x.h) await ft("jpegAbort", x.h).catch(() => {});
  x.h = 0;
  if (!x.sink) return;
  await x.sink.abort();
  f.why = "JPEG: " + why + ": out/" + f.base + ".jpg not kept";
}
// a frame whose files are all closed (the DNG written): done, its JPEG
// recorded (frames[].out; a rescan's older JPEG and thumb go once
// scan.json names the new ones), said
function wrDone(q, f) {
  if (f.done) return;
  f.done = 1;
  if (!landed.includes(f.n)) landed.push(f.n);
  landed.sort((a, b) => a - b);
  rescan.delete(f.n);
  failed.delete(f.n);
  ledFailed.delete(f.n);
  scanning.delete(f.n);
  const out = f.jpg && f.jpg.done && f.jpg.out;
  if (out && scan && scanAt === q.s) {
    const e = scanFrame(f.n),
      old = e.out,
      dir = q.dir;
    e.out = out;
    scanSave().then((ok) => {
      if (!ok || !old || old.file === out.file) return;
      scanGone(dir, old.file);
      scanGone(dir, old.thumb);
    });
    // with dust removal, or its noise reduction changed while it was
    // written: its JPEG again, from the DNG now whole
    if (dustOf(f.n) || !sameDetail(out.detail, nrOf(f.n))) outRender(q.s, f.n);
  }
  const j = out ? ", out/" + f.base + ".jpg and its thumb" : "";
  wrSay(f.n, "wrote " + q.s + "/raw/" + f.base + ".dng" + j + (f.why ? "; " + f.why : ""), !!f.why);
  if (f.n === sel) stateCtrls(sel);
  drawMarks();
  jobs();
}
// one frame let go: its handles, its files removed (nothing left),
// failed in the scan, said. Every frame of the window gone while it
// still scans: its task stopped, the scanner has nowhere to put it
// (plan decision U14)
async function wrDrop(q, f, why) {
  if (f.done || f.dead) return;
  f.dead = 1;
  const files = [f.dng, f.jpg].filter((x) => x && x.sink).map((x) => x.sink.file);
  await wrLetGo(f);
  if (files.length) scanFailed(q, f.n, why);
  failed.add(f.n);
  wrSay(f.n, "frame " + f.n + ": " + why + (files.length ? ": nothing kept" : ""), 1);
  if (!q.halt && q.fs.length === q.n && q.fs.every((x) => x.dead) && q.td.state === "open")
    api("/api/tasks/" + q.id, { method: "DELETE" }).catch(() => {});
}
// the window's data ended whole: a frame still open did not get its last
// row (rule 9); every frame closed, the window's spool goes (S4)
async function wrEnd(q) {
  if (q.dead) return;
  q.dead = 1;
  for (const f of q.fs) {
    if (f.done || f.dead) continue;
    if (!f.dng.done) {
      await wrDrop(q, f, "the window ended before its last row");
      continue;
    }
    await wrJpegDrop(q, f, "the window ended before its last row");
    wrDone(q, f);
  }
  wrOn.delete(q.k);
  SD.feed(q.td, 0);
  if (!spoolKeep) SD.remove(q.s, q.name);
  q.fin(q.fs.length ? 1 : 0);
  wrShow();
}
// the window's data failed or stopped: every frame open let go (its
// spool stays for a reload; a task that ended short removes it: done)
async function wrFail(q, why) {
  if (q.dead) return;
  q.dead = 1;
  wrOn.delete(q.k);
  SD.feed(q.td, 0);
  for (const f of q.fs) await wrDrop(q, f, why);
  const fr = framesOf(q.name);
  // the data failed before a frame opened: its DNG failed too (plan
  // decision 13); a page let go (a scan switch, a reload) is no outcome
  if (q.short)
    for (const n of q.todo)
      if (!q.fs.some((f) => f.n === n)) scanFailed(q, n, why);
  if (!q.fs.length && why !== "stopped")
    wrSay(0, "frame" + (fr.length > 1 ? "s " : " ") + fr.join(", ") + ": not written: " + why, 1);
  q.fin(0);
  wrShow();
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
    u: "res+",
    j: "res-",
    m: "peek",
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
    g: "res+",
    h: "res-",
    m: "peek",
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
  "res+": "resolution up",
  "res-": "resolution down",
  peek: "focus peek on / off",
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
    "res+": () => resStep(1),
    "res-": () => resStep(-1),
    peek: () => sel && frameSet(sel, ppiOf(sel), peekOf(sel) ? 0 : 1),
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
    $("dlg").open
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
async function liveUp() {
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
// this scan's undo and redo stacks (tab memory only, plan Q3): one entry
// per edit, the job text and the page's sets before it (the buttons and
// the keys read them from here on)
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
  $("fppi").onchange = () => frameSet(sel, +$("fppi").value, peekOf(sel));
  $("fpk").onchange = () => frameSet(sel, ppiOf(sel), $("fpk").checked ? 1 : 0);
  $("fdust").onchange = () => dustSet(sel, $("fdust").checked);
  $("fnr").onchange = () => nrSet(sel, $("fnr").checked);
  $("pfilm").onchange = () => setFilm("printEmulsion", $("pfilm").value);
  $("ppaper").onchange = () => setFilm("printPaper", $("ppaper").value);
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
  $("tc").onclick = cancelStart;
  $("clr").onclick = clearQ;
  $("inv").onclick = invToggle;
  $("kh").onclick = (e) => {
    e.preventDefault();
    keymap();
  };
  $("stop").onclick = async () => {
    qTouch++;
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
      const old = (scan && scan.job) || "";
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
  // the screen or the header above the work area changed: the work area
  // fitted again, the large view drawn again for its bed (one render for
  // a burst: redraw)
  let bed = "";
  const refit = () => {
    fitWork();
    drawMarks();
    // the review hidden (another screen): nothing to fit; a phone's bed
    // is as tall as its print: only its width counts
    const b = $("bw"),
      now = wideView() ? b.clientWidth + "x" + b.clientHeight : String(b.clientWidth);
    if (!b.clientWidth || (wideView() && !b.clientHeight) || now === bed) return;
    bed = now;
    if (sel && !zoomed) redraw();
  };
  addEventListener("resize", refit);
  new ResizeObserver(refit).observe(document.querySelector("header"));
  new ResizeObserver(refit).observe($("bw"));
}
