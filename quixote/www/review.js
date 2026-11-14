// SPDX-License-Identifier: GPL-2.0-or-later
// The review screen (index.html loads it deferred): the live preview bar
// and the strip's frames as the preview arrives (the engine's streaming
// detector seals each frame once the gap after it shows: it can be judged
// at once and is locked from then on), one at a time (a positive of each, its name,
// crop, turn and C/M/Y/D, confirm or skip), the job list (confirmed frames
// go to the box's batch a moment after the last decision; a crop on a
// frame already scanned asks for a rescan), the prints as frames land,
// the downloads and the keymaps (qwerty, dvorak). Shares index.html's globals ($, ft, api, get, cur,
// ...). Numbers and pixels come from the engine (ftweb.js); this is glue.
"use strict";
const CSS = `#rv .bar{background:linear-gradient(#262019,#120f0d);border-block:1px solid var(--line);padding:8px 0;margin-top:6px}
#live{display:block;width:100%;height:auto;max-height:140px;object-fit:contain;cursor:pointer;image-rendering:auto}
.prog{margin:8px 0 2px;height:6px;background:var(--panel);border:1px solid var(--line);overflow:hidden}.prog div{height:100%;width:0;background:var(--amber);transition:width .3s}
#rv .st{flex:1;font-size:13px;min-height:1.4em}#rv .st.err,#fbad{color:var(--red)}.stop{border-color:var(--red);color:var(--red)}
#fz{display:block;width:240px;height:64px}
#thumbs{display:flex;gap:8px;overflow-x:auto;padding:8px 0}
.th{position:relative;flex:none;border:2px solid transparent;background:#000;cursor:pointer;padding:0;min-height:0}
.th canvas{display:block;height:84px}.th.sel{border-color:var(--amber)}
.th span{position:absolute;left:3px;font-size:10px;line-height:1.3;padding:0 4px;background:#000b}.th .n{top:3px}.th .b{bottom:3px}
.b.confirmed,.b.queued{color:var(--amber)}.b.scanning{color:#ffd04a}.b.done{color:var(--ok)}.b.skipped,.b.under{color:var(--dim)}.b.retry{color:var(--red)}
.view{display:grid;grid-template-columns:1fr 260px;gap:14px;align-items:start}
@media (max-width:760px){.view{grid-template-columns:1fr}}
#bw{background:#000;text-align:center;overflow:hidden}#bw.z{overflow:auto;max-height:80vh;text-align:left}
#big{max-width:100%;vertical-align:top;touch-action:none}#bw.z #big{max-width:none}
aside input{width:100%}aside .row{margin-top:8px}
.k{display:flex;align-items:center;gap:6px;margin-top:6px}.k i{width:1.2em;font-style:normal;color:var(--dim)}.k b{width:2.6em;text-align:center}.k button{min-width:40px;padding:6px 0}
#fno{color:var(--amber)}#jobs td:last-child{color:var(--dim)}
pre{white-space:pre-wrap;word-break:break-all;max-height:240px;overflow:auto;background:#0008;padding:8px;font-size:12px}
details{color:var(--dim);font-size:12px;margin-top:12px}
#toast{position:fixed;left:50%;bottom:20px;transform:translateX(-50%);background:var(--panel);border:1px solid var(--amber);padding:10px 14px;display:flex;gap:12px;align-items:center;z-index:5}
dialog{background:var(--panel);color:var(--ink);border:1px solid var(--amber);max-width:420px}
#km{position:fixed;inset:10% 10% auto;background:var(--panel);border:1px solid var(--line);padding:14px;z-index:6;max-height:80vh;overflow:auto}
#km td{padding:3px 10px 3px 0;border:0}kbd{color:var(--amber);font:inherit}`;
const HTML = `<div class="bar"><canvas id="live" width="1" height="1" aria-label="the strip"></canvas></div>
<div class="prog"><div id="pb"></div></div>
<div class="row"><span class="st" id="rst"></span><span class="note" id="bat"></span><button id="clr" hidden>Clear queue</button><button id="rsm" hidden>Restart from failed</button><button id="again" hidden>Preview again</button><button id="stop" class="stop" disabled>Stop</button></div>
<div class="note"><span id="fet"></span> <span id="fbad"></span> <span id="gridn"></span></div>
<canvas id="fz" hidden></canvas>
<div id="thumbs"></div>
<div class="view"><div id="bw"><canvas id="big" width="0" height="0"></canvas></div>
<aside><div>frame <b id="fno">—</b> · <span id="fst" class="b"></span></div>
<div class="row"><input id="name" aria-label="Frame name" spellcheck="false" autocomplete="off"></div>
<div id="keys"></div>
<div class="row"><button id="tl" title="turn left">↺</button><button id="tr" title="turn right">↻</button><button id="zm" title="zoom 1:1 / fit">1:1</button></div>
<div class="row"><button id="prev" aria-label="previous frame">‹</button><button id="skip">Skip</button><button id="ok" class="go">Confirm</button><button id="next" aria-label="next frame">›</button></div>
<div class="row"><button id="dl">Download</button><button id="all">All (zip)</button></div>
<p class="note"><a href="#" id="kh">keys (?)</a></p></aside></div>
<h2>Jobs</h2><table id="jobs"></table><div id="ppin" class="note"></div><div id="notes" class="note"></div>
<details><summary>Log</summary><pre id="log"></pre></details>
<div id="toast" hidden><span id="tt"></span><button id="tc">Cancel</button></div>
<dialog id="dlg"><p id="dq"></p><div class="row"><button id="dr">Rescan (R)</button><button id="dk">Keep old crop (K)</button><button id="dx">Cancel (Esc)</button></div></dialog>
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
  scanning = new Set(),
  rescan = new Set(),
  cropped = new Set(),
  zoomed = 0;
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
// the streamed preview: raw lines not yet fed (before strip.raw.cal is
// there), begun, the holder grid used; waiting: every frame decided, the
// next sealed frame is picked; jobPut: strip.job is the page's
let sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 },
  waiting = 0,
  jobPut = 0,
  jobDirty = 0;
const NN = (n) => String(n).padStart(2, "0"),
  frame = (n) => frames.find((f) => f.n === n);
const autoName = (n) => cur + "_frame" + NN(n);
// partial and half frames: under construction. A window keeps one pixel
// count, so their shorter long side would raise the ppi of their whole
// run; they wait for per-frame resolution
const UC = "under construction",
  blocked = (f) => f.type === "partial" || f.type === "half";
function stateOf(f) {
  return blocked(f)
    ? UC
    : scanning.has(f.n)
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
  frames = [];
  dec = {};
  landed = [];
  sel = 0;
  kk = {};
  scanning.clear();
  tk.clear();
  failed.clear();
  cutDone.clear();
  task = null;
  rescan.clear();
  cropped.clear();
  wins.clear();
  pvOk = 0;
  pvImg = null;
  unfetched.clear();
  fe = {};
  fetchBad();
  fetching("");
  sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 };
  waiting = 0;
  jobPut = 0;
  jobDirty = 0;
  gridNote();
  $("thumbs").innerHTML = "";
  $("jobs").innerHTML = "";
  $("notes").textContent = "";
  $("ppin").textContent = "";
  $("log").textContent = "";
  $("pb").style.width = "0";
  $("again").hidden = true;
  $("rsm").hidden = true;
  drawBig();
  const snap = await api("/api/tasks").catch(() => ({ tasks: [] }));
  if (!ctl()) return viewer(snap);
  info = parseKV((await get(S("files/strip.scan"))) || "");
  scanPx = 0;
  if (info.ppi)
    try {
      scanPx = (await ft("resolutions", [+info.ppi]))[0].px;
    } catch (e) {
      st(e.message, 1);
    }
  resumeOffer();
  // this strip's preview in the queue and not yet taken in by a page (no
  // strip.preview.job): streamed, the raw read from its start as the
  // live bar reads it; else the strip from its files. The queue's tasks
  // then follow from the snapshot
  const p = snap.tasks.find((x) => x.strip === s && x.kind === "preview");
  if (p && !(await get(F("strip.preview.job")))) {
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

// the standard preview's .txt before strip.raw.txt is written (after the raw)
const PVM = () => "px=" + (lv.px || 666) + "\nx=2\nbin=12\n",
  slideOf = () => filmOf(emOf()) === "slide";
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
}
// the strip's files -> frames (the preview replayed through the streaming
// detector: the same frames it showed), decisions, prints
async function load() {
  const s = cur;
  const [raw, cal, faul, mt] = await Promise.all([
    get(F("strip.raw"), 1),
    get(F("strip.raw.cal"), 1),
    get(F("strip.raw.faul"), 1),
    get(F("strip.raw.txt")),
  ]);
  if (s !== cur) return;
  if (!raw || !cal) {
    $("again").hidden = !!pvOpen();
    if (!$("rst").classList.contains("err")) st("no preview yet");
    return;
  }
  meta = mt || PVM();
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
  pvImg = await bar(raw);
  // the frames from the preview at once; scanned windows (tens of MB each)
  // are cut after, each frame redrawn as its print lands
  drawStrip();
  jobs();
  const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
  await thumbs();
  if (first) await pick(first.n);
  st("");
  const l = await api(S("files")).catch(() => []),
    ws = await winFiles(l.map((x) => x.name));
  for (const n of ws) wins.add(n);
  for (const [i, n] of ws.entries())
    landQ = landQ
      .then(async () => {
        if (s !== cur) return;
        st("loading scanned window " + (i + 1) + "/" + ws.length + " …");
        const before = landed.slice();
        await cut(n, 1);
        const nw = landed.filter((x) => !before.includes(x));
        if (s !== cur) return;
        await reprint();
        await thumbs(landed.slice());
        jobs();
        drawStrip();
        if (landed.includes(sel)) await pick(sel);
        if (i === ws.length - 1) st("");
      })
      .catch((e) => st(e.message, 1));
}
// strip.job: the page's (it differs from the box's strip.preview.job):
// its windows (crops) onto the replayed frames; else the page writes it
async function ownJob() {
  const [j, pj] = await Promise.all([
    get(S("strip.job")),
    get(F("strip.preview.job")),
  ]);
  if (j && j !== pj)
    try {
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
// and under construction 0); not while the preview is still coming (its
// end writes it)
async function putJob() {
  if (!frames.length) return;
  if (pvOpen()) {
    jobDirty = 1;
    return;
  }
  const sz = frames.map((f) =>
    blocked(f) || dec[f.n] === "skipped" ? 0 : scanPx,
  );
  if (!sz.some((x) => x > 0)) return;
  try {
    const r = await ft("plan", sz);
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
  $("thumbs").innerHTML = "";
  meta = PVM();
  await edits();
  jobs();
  gridNote();
  drawBig();
}
// raw lines (whole) to the stream: begun once strip.raw.cal is there (it is
// written before the raw); till then they wait and the live bar goes on
async function streamGrow(b, now) {
  if (sv.dead) return;
  if (b && b.length) sv.pend.push(b);
  try {
    if (!sv.begun) {
      if (!now && Date.now() - sv.at < 1000) return;
      sv.at = Date.now();
      const [cal, faul] = await Promise.all([
        get(F("strip.raw.cal"), 1),
        get(F("strip.raw.faul"), 1),
      ]);
      if (!cal) return;
      try {
        await ft("streamBegin", cal, PVM(), faul, slideOf());
      } catch (e) {
        return;
      }
      sv.begun = 1;
      pvOk = 1;
    }
    while (sv.pend.length)
      await sealed(await ft("streamFeed", sv.pend.shift()));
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
  for (const f of r.frames) {
    frames.push(f);
    addThumb(f);
  }
  jobs();
  if (!sel || waiting) {
    const p = r.frames.find((f) => stateOf(f) === "pending") || r.frames[0];
    await pick(p.n);
  }
  await thumbs(r.frames.map((f) => f.n));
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
  if (!lv.bad && !sv.dead) {
    // the box may have ended before a line event reached this page: the
    // bar's length from strip.raw.txt then
    const m =
      $("live").width < 2 &&
      ((await get(F("strip.raw.txt"))) || "").match(/^lines=(\d+)$/m);
    await liveGrow(m ? +m[1] : 0, 1);
    await streamGrow(null, 1);
  }
  if (s !== cur) return;
  if (!sv.begun || lv.bad || sv.dead) return end(), load();
  end();
  if (ok)
    await sealed(
      await ft("streamEnd").catch(
        (e) => (st("preview: " + e.message, 1), null),
      ),
    );
  meta = (await get(F("strip.raw.txt"))) || meta;
  if (ok && frames.length)
    await api(S("strip.preview.job"), {
      method: "PUT",
      body: await ft("jobText"),
    }).catch((e) => st("strip.preview.job: " + e.message, 1));
  await putJob();
  pvImg = copyBar();
  drawStrip();
  jobs();
  if (!frames.length) {
    $("again").hidden = false;
    st(ok ? "no frame found" : "stopped: no frame sealed");
  }
}
// the strip bar: the preview's raw drawn whole (no strip.png: the box
// does no image work), or the live bar copied once the preview ended
async function bar(raw) {
  const px = await ft("previewPx"),
    L = px * 6,
    n = Math.floor(raw.length / L);
  if (!n) return null;
  const d = await ft(
      "liveRows",
      raw.subarray(0, n * L),
      px,
      !slideOf(),
      1,
    ),
    o = new OffscreenCanvas(d.w, d.h),
    c = document.createElement("canvas");
  o.getContext("2d").putImageData(
    new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
    0,
    0,
  );
  c.width = d.h;
  c.height = d.w;
  const x = c.getContext("2d");
  x.setTransform(0, 1, 1, 0, 0, 0);
  x.drawImage(o, 0, 0);
  return c;
}
function copyBar() {
  const l = $("live");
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
// ledger's task ids; those it no longer holds first)
async function winFiles(names) {
  const led = (await get("/api/ledger")) || "",
    id = {};
  for (const m of led.matchAll(
    /^task id=(\d+) .*?strip=(\S+) kind=\w+ name=(\S+) .*result=done/gm,
  ))
    if (m[2] === cur) id[m[3]] = +m[1];
  return names
    .filter((n) => n.endsWith(".raw") && WIN.test(n.slice(0, -4)))
    .map((n) => n.slice(0, -4))
    .sort((a, b) => (id[a] || 0) - (id[b] || 0) || (a < b ? -1 : 1));
}
// a scanned window: its raw streamed (fetchBig), then cut. Never throws:
// a window not fetched is said (#fbad) and its frames wait for a reload
async function cut(name, quiet) {
  const s = cur,
    file = name + ".raw";
  let fr = [],
    mb = "";
  if (cutDone.has(name)) return;
  try {
    const [cal, txt, faul] = await Promise.all([
      get(F(file + ".cal"), 1),
      get(F(file + ".txt")),
      get(F(file + ".faul"), 1),
    ]);
    if (s !== cur) return;
    if (!cal || !txt) return quiet || st(file + ": files missing", 1);
    fr = framesOf(name);
    // the share keys ft scan --job appended to the .txt: the page's now
    const ks = keysOf(name) || (await ft("shareKeys", fr, scanPx)),
      mt = new TextEncoder().encode(txt + ks);
    const raw = await fetchBig(F(file), (k, n) => {
      if (s !== cur) return 0;
      const m = MB(k) + "/" + MB(n);
      if (m !== mb) {
        mb = m;
        fetching(file + ": fetching " + m + " MB");
      }
      return 1;
    });
    if (s !== cur) return;
    if (!raw) return quiet || st(file + ": files missing", 1);
    for (const x of fr) unfetched.delete(x);
    delete fe[name];
    fetchBad();
    try {
      const r = await ft("cut", raw, cal, mt, faul);
      for (const f of r.frames) {
        if (!landed.includes(f.frame)) landed.push(f.frame);
        rescan.delete(f.frame);
        failed.delete(f.frame);
      }
      landed.sort((a, b) => a - b);
      cutDone.add(name);
    } catch (e) {
      if (!quiet) st(file + ": " + e.message, 1);
    }
  } catch (e) {
    if (s !== cur) return;
    for (const x of fr) unfetched.add(x);
    fe[name] = file + ": " + e.message;
    fetchBad();
  } finally {
    if (s === cur) fetching("");
  }
}
// a window's raw: hundreds of MB, most of an hour over the box's Wi-Fi.
// Streamed with its progress (on(bytes, of n); 0 from on stops: null); a
// broken transfer goes on by Range from the bytes in hand (ftwebd answers
// 1 MB a time), after a pause while attempts in a row bring nothing;
// null if the file is missing
const MB = (b) => (b / 1048576).toFixed(0),
  fetching = (m) => ($("fet").textContent = m),
  fetchBad = () => ($("fbad").textContent = Object.values(fe).join(" · "));
async function fetchBig(p, on) {
  let buf = null,
    k = 0,
    n = 0;
  for (let fails = 0; ; ) {
    const k0 = k;
    let e = "";
    try {
      const r = await fetch(p, {
        headers: H(k ? { Range: "bytes=" + k + "-" } : {}),
      });
      if (r.status === 404 && !buf) return null;
      if (!r.ok) throw new Error(r.status + " " + r.statusText);
      if (!buf) {
        n = +r.headers.get("Content-Length");
        buf = new Uint8Array(n);
      }
      for (const rd = r.body.getReader(); ; ) {
        const { done, value } = await rd.read();
        if (done) break;
        if (k + value.length > n)
          throw new Error("longer than " + n + " bytes");
        buf.set(value, k);
        k += value.length;
        if (!on(k, n)) {
          rd.cancel();
          return null;
        }
      }
      if (k >= n) return buf;
    } catch (x) {
      e = x.message;
    }
    fails = k > k0 ? 0 : fails + 1;
    if (fails > 4)
      throw new Error(
        "stopped at " +
          MB(k) +
          (n ? "/" + MB(n) : "") +
          " MB: " +
          (e || "no data"),
      );
    if (e) await new Promise((y) => setTimeout(y, 500 * (fails + 1)));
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
let lv = {
  off: 0,
  first: 1,
  rest: new Uint8Array(0),
  n: 0,
  px: 0,
  line: 0,
  busy: 0,
  at: 0,
  bad: 0,
};
function liveReset() {
  const c = $("live");
  lv = {
    off: 0,
    first: 1,
    rest: new Uint8Array(0),
    n: 0,
    px: 0,
    line: 0,
    busy: 0,
    at: 0,
    bad: 0,
  };
  c.width = 1;
  c.height = 1;
}
async function liveGrow(n, force) {
  if (lv.bad || (!force && (lv.busy || Date.now() - lv.at < 900))) return;
  while (lv.busy) await new Promise((y) => setTimeout(y, 50));
  lv.busy = 1;
  lv.at = Date.now();
  try {
    if (!lv.px) lv.px = await ft("previewPx");
    const c = $("live");
    if (n && c.width !== n) {
      c.width = n;
      c.height = lv.px;
      lv.n = n;
    }
    // ftwebd answers 1 MB a read: a few in a row to catch up (a reload)
    for (let i = 0; i < (force ? 1e4 : 8); i++) {
      const r = await fetch(F("strip.raw"), {
        headers: H({ Range: "bytes=" + lv.off + "-" }),
      });
      if (r.status === 416) break;
      if (r.status !== 206) throw new Error(r.status);
      const b = new Uint8Array(await r.arrayBuffer());
      if (!b.length) break;
      lv.off += b.length;
      const all = new Uint8Array(lv.rest.length + b.length);
      all.set(lv.rest);
      all.set(b, lv.rest.length);
      const L = lv.px * 6,
        k = Math.floor(all.length / L);
      lv.rest = all.slice(k * L);
      if (k) {
        const chunk = all.slice(0, k * L),
          d = await ft("liveRows", chunk, lv.px, !slideOf(), lv.first);
        lv.first = 0;
        const o = new OffscreenCanvas(d.w, d.h);
        o.getContext("2d").putImageData(
          new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
          0,
          0,
        );
        if (c.width > 1) {
          const x = c.getContext("2d");
          x.setTransform(0, 1, 1, 0, 0, 0);
          x.drawImage(o, 0, lv.line);
          x.setTransform(1, 0, 0, 1, 0, 0);
        }
        lv.line += d.h;
        await streamGrow(chunk);
      }
      if (b.length < 1 << 20) break;
    }
  } catch (e) {
    lv.bad = 1;
  } finally {
    lv.busy = 0;
  }
}
function drawStrip() {
  const c = $("live"),
    i = pvImg;
  if (!i) return;
  c.width = i.naturalWidth || i.width;
  c.height = i.naturalHeight || i.height;
  const x = c.getContext("2d");
  x.drawImage(i, 0, 0);
  for (const f of frames) {
    const s = stateOf(f);
    x.lineWidth = f.n === sel ? 8 : 4;
    x.strokeStyle =
      f.n === sel
        ? "#ff9a1f"
        : s === "done"
          ? "#7fd17f"
          : s === "skipped" || blocked(f)
            ? "#5a4e44"
            : "#fff8";
    x.strokeRect(f.x, f.y, f.w, f.h);
  }
}

// thumbnails: each frame as it will print (scanned: the scan's print)
function addThumb(f) {
  const b = document.createElement("button");
  b.className = "th";
  b.id = "th" + f.n;
  b.innerHTML =
    '<canvas></canvas><span class="n">' +
    f.n +
    '</span><span class="b"></span>';
  b.onclick = () => pick(f.n);
  $("thumbs").append(b);
  badge(f);
}
async function thumbs(only) {
  const t = $("thumbs");
  if (!only) {
    t.innerHTML = "";
    for (const f of frames) addThumb(f);
  } // every state at once, the prints after
  for (const f of frames)
    if (!only || only.includes(f.n)) {
      badge(f);
      await paintTo($("th" + f.n).querySelector("canvas"), f.n, 240).catch(
        () => {},
      );
    }
}
function badge(f) {
  if (f.n === sel) {
    const r = inRun(f);
    $("skip").disabled = r;
    $("skip").title = r ? RUN(f) : "";
  }
  const b = $("th" + f.n);
  if (!b) return;
  const s = stateOf(f);
  b.classList.toggle("sel", f.n === sel);
  const e = b.querySelector(".b");
  e.className = "b " + s;
  e.textContent = s;
}
async function paintTo(c, n, edge) {
  const d = landed.includes(n)
    ? await ft("display", n, edge)
    : pvOk
      ? await ft("previewPrint", n, edge)
      : null;
  if (!d) return null;
  c.width = d.w;
  c.height = d.h;
  c.getContext("2d").putImageData(
    new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h),
    0,
    0,
  );
  return c;
}

// the large view: the print in its box, the strip around it, the crop
let G = null,
  drag = null,
  bigPrint = null;
async function drawBig() {
  const c = $("big"),
    f = frame(sel);
  if (!f) {
    c.width = c.height = 0;
    return;
  }
  const bw = $("bw"),
    dpr = devicePixelRatio,
    r = await ft("rotation", f.n).catch(() => 0);
  if (zoomed) {
    bigPrint = await paintTo(document.createElement("canvas"), f.n, 2e4);
    if (!bigPrint) return;
    c.width = bigPrint.width;
    c.height = bigPrint.height;
    c.style.width = c.width / dpr + "px";
    c.getContext("2d").drawImage(bigPrint, 0, 0);
    G = null;
    return;
  }
  c.style.width = "";
  const b = f,
    m = 0.12 * Math.max(b.w, b.h),
    I = pvImg || (lv.line && $("live").width > 1 ? $("live") : null),
    iw = I ? I.naturalWidth || I.width : b.x + b.w + m,
    ih = I ? I.naturalHeight || I.height : b.y + b.h + m;
  const V = { x: Math.max(0, b.x - m), y: Math.max(0, b.y - m) };
  V.w = Math.min(iw, b.x + b.w + m) - V.x;
  V.h = Math.min(ih, b.y + b.h + m) - V.y;
  const tw = r % 180 ? V.h : V.w,
    th = r % 180 ? V.w : V.h,
    CW = Math.round(bw.clientWidth * dpr),
    CH = Math.round(Math.min(innerHeight * 0.66, 640) * dpr),
    k = Math.min(CW / tw, CH / th);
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
  x.fillStyle = "#000";
  x.fillRect(0, 0, c.width, c.height);
  x.setTransform(1, 0, 0, 1, 0, 0);
  x.translate(G.cx, G.cy);
  x.rotate((r * Math.PI) / 180);
  x.scale(k, k);
  x.translate(-G.vx, -G.vy);
  if (I) {
    x.globalAlpha = 0.4;
    x.drawImage(I, V.x, V.y, V.w, V.h, V.x, V.y, V.w, V.h);
    x.globalAlpha = 1;
  }
  x.setTransform(1, 0, 0, 1, 0, 0);
  // the thumbnail stands in at once; the print at full size replaces it
  const S = toScreen(drag ? drag.box : f),
    tc = $("th" + f.n) && $("th" + f.n).querySelector("canvas");
  if (!bigPrint && tc && tc.width > 1) x.drawImage(tc, S.x, S.y, S.w, S.h);
  if (!bigPrint) {
    const n = f.n;
    bigPrint = await paintTo(
      document.createElement("canvas"),
      n,
      Math.round(Math.max(S.w, S.h)),
    );
    if (sel !== n) return;
  }
  if (bigPrint) x.drawImage(bigPrint, S.x, S.y, S.w, S.h);
  x.strokeStyle = started(f) && !rescan.has(f.n) ? "#7fd17f" : "#ff9a1f";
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
  if (blocked(f)) {
    st("frame " + f.n + " (" + f.type + "): " + UC, 1);
    return drawBig();
  }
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
  // the engine cuts the frame again; strip.job keeps the window (at the
  // preview's end while it runs: the box writes strip.job then)
  try {
    await ft("frameBox", f.n, [b.x, b.y, b.w, b.h], meta);
    Object.assign(f, { x: b.x, y: b.y, w: b.w, h: b.h });
    cropped.add(f.n);
    if (!pvOpen()) await putJob();
    bigPrint = null;
    await drawBig();
    drawStrip();
    thumbs([f.n]);
    jobs();
    maybeStart();
  } catch (e) {
    st(e.message, 1);
    drawBig();
  }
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

// one frame selected: its controls
async function pick(n) {
  const f = frame(n);
  if (!f) return;
  sel = n;
  waiting = 0;
  bigPrint = null;
  for (const g of frames) badge(g);
  $("fno").textContent = n;
  $("fst").className = "b " + stateOf(f);
  $("fst").textContent = stateOf(f);
  $("name").placeholder = autoName(n);
  $("name").value = await ft("name", n).catch(() => "");
  kk[n] = await ft("printGet", n).catch(() => [0, 0, 0, 0]);
  keys(kk[n]);
  $("dl").disabled = !landed.includes(n);
  $("all").disabled = !landed.length;
  drawStrip();
  await drawBig();
  const t = $("th" + n);
  if (t) t.scrollIntoView({ block: "nearest", inline: "nearest" });
}
function keys(k) {
  $("keys").innerHTML = "";
  "CMYD".split("").forEach((c, i) => {
    const s = document.createElement("div");
    s.className = "k";
    s.innerHTML =
      "<i>" +
      c +
      '</i><button aria-label="' +
      c +
      ' minus">−</button><b>' +
      (k[i] > 0 ? "+" : "") +
      k[i] +
      '</b><button aria-label="' +
      c +
      ' plus">+</button>';
    const b = s.querySelectorAll("button");
    b[0].onclick = () => click(i, -1);
    b[1].onclick = () => click(i, 1);
    $("keys").append(s);
  });
}
let q = Promise.resolve();
const serial = (fn) => (q = q.then(fn).catch((e) => st(e.message, 1)));
const click = (i, d) =>
  serial(async () => {
    const n = sel;
    if (!n) return;
    const k = kk[n].slice();
    k[i] += d;
    await ft("clicks", n, k);
    kk[n] = k;
    if (n === sel) {
      keys(k);
      bigPrint = null;
      await drawBig();
    }
    savePrint();
    thumbs([n]);
  });
const reset = () =>
  serial(async () => {
    const n = sel;
    if (!n) return;
    await ft("clicks", n, [0, 0, 0, 0]);
    kk[n] = [0, 0, 0, 0];
    keys(kk[n]);
    bigPrint = null;
    await drawBig();
    savePrint();
    thumbs([n]);
  });
const turn = (d) =>
  serial(async () => {
    const n = sel;
    if (!n) return;
    await ft("rotate", n, ((await ft("rotation", n)) + d + 360) % 360);
    bigPrint = null;
    await drawBig();
    savePrint();
    thumbs([n]);
  });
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
                f.n + " " + (blocked(f) ? "skipped" : dec[f.n] || "pending"),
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
    savePrint();
    st("");
  } catch (e) {
    st(e.message, 1);
  }
}
function decide(d) {
  const f = frame(sel);
  if (!f) return;
  if (blocked(f))
    return st(
      "frame " +
        f.n +
        " (" +
        f.type +
        "): " +
        UC +
        ": " +
        f.type +
        " frames wait for per-frame resolution",
      1,
    );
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
  badge(f);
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
      badge(f);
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
function step(d) {
  const i = frames.findIndex((f) => f.n === sel) + d;
  if (i >= 0 && i < frames.length) pick(frames[i].n);
}

// the job list; confirmed frames go to the box's batch (a FIFO of jobs
// run one after the other) a moment after the last decision
function jobs() {
  const t = $("jobs");
  t.innerHTML = "<tr><th>Frame</th><th>Name</th><th>State</th></tr>";
  for (const f of frames) {
    const r = t.insertRow();
    r.insertCell().textContent = f.n;
    r.insertCell().textContent = autoName(f.n);
    r.insertCell().textContent = stateOf(f);
    ft("name", f.n)
      .then((v) => {
        if (v) r.cells[1].textContent = v;
      })
      .catch(() => {});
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
      for (const f of frames) badge(f);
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
// view: until the last line read from strip.raw is fed, whatever the box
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
const todoFrames = () =>
  frames
    .filter(
      (f) =>
        !blocked(f) &&
        dec[f.n] === "confirmed" &&
        !jobOf(f.n) &&
        !failed.has(f.n) &&
        ((!landed.includes(f.n) && !unfetched.has(f.n)) || rescan.has(f.n)),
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
// while a window sweeps (nothing saved, or a check at a higher scale),
// the windows after it wait for its answer (ft measured one window and
// carried the rest). One change to the queue at a time (bq); a frame no
// longer confirmed when its turn comes stays out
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
      for (const f of frames) badge(f);
    })
    .catch((e) => st(e.message, 1)));
// frames ns planned (the rest skipped): each frame's depth of field. One
// pixel count per window: a cropped or partial frame needs more ppi for
// it, and its window scans at that; said, not hidden
async function planFor(ns) {
  await ft(
    "plan",
    frames.map((f) => (ns.includes(f.n) ? scanPx : 0)),
  );
  const j = await ft("jobJson", meta),
    ds = {};
  for (const f of j.frames) if (f.group) ds[f.n] = f.dof;
  const top = Math.max(...j.frames.map((f) => f.ppi)),
    why = ns.filter((n) => cropped.has(n));
  $("ppin").textContent =
    top > +info.ppi + 1
      ? "note: this scan runs at " +
        top +
        " ppi, not " +
        info.ppi +
        ": every frame gets " +
        scanPx +
        " px on its long side" +
        (why.length
          ? ", and frame" +
            (why.length > 1 ? "s " : " ") +
            why.join(", ") +
            " (cropped) need" +
            (why.length > 1 ? "" : "s") +
            " more ppi for that"
          : "")
      : "";
  return ds;
}
// the windows of frames ns as tasks at the queue's tail; a full queue
// (507) keeps the frames back until a task ends
async function postPlan(ns, re) {
  const ds = await planFor(ns),
    ts = await ft("tasks", cur, "share", await get(S("strip.focus")));
  for (const t of ts) {
    if (sweeping()) return;
    const fr = framesOf(t.name);
    if (t.none) {
      for (const n of fr) failed.add(n);
      st("frames " + fr.join(", ") + ": " + t.none + ": not scanned", 1);
      continue;
    }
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
      dof: ds[fr[0]] || 0,
      rescan: re,
      sharp: [],
      more: [],
    };
    own(j);
  }
}
// a task this page sent: the event stream may have brought it first
// (without what the page sent): merged there; a sweep already waiting is
// answered now
function own(j) {
  const x = tk.get(j.id);
  if (x) {
    for (const k of ["body", "keys", "dof", "rescan"]) x[k] = j[k];
    j = x;
  } else tk.set(j.id, j);
  keep(j);
  if (j.srv === "waiting") answer(j);
  return j;
}
// what the page sent for a task, kept per tab (a reload answers its
// sweep and cuts its window with them): body, share keys, scores so far
const keep = (j) =>
  ss(
    "t:" + cur + ":" + j.name,
    JSON.stringify({ body: j.body, keys: j.keys, sharp: j.sharp, more: j.more }),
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

// the queue (one event stream: "queue" snapshots, "session" changes, the
// tasks' "line"s): this strip's tasks followed; a sweep waiting answered;
// an ended task's frames that did not land to retry. After a 507 the
// frames wait until a task leaves the queued|running|waiting set (ended
// or dropped: a slot free), not for any snapshot
function watchQ() {
  if (es) es.close();
  es = new EventSource("/api/tasks/events" + (tok ? "?token=" + tok : ""));
  es.addEventListener("queue", (e) => onQueue(JSON.parse(e.data)));
  es.addEventListener("session", (e) => onSession(JSON.parse(e.data)));
  es.addEventListener("line", (e) => {
    const d = JSON.parse(e.data);
    onLine(d.text, d.id);
  });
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
const onQueue = (q) =>
  (bq = bq
    .then(async () => {
      const s = cur,
        top = Math.max(0, ...q.tasks.map((x) => x.id)),
        now = new Set(q.tasks.filter((x) => !ended(x.state)).map((x) => x.id)),
        freed = [...live].some((id) => !now.has(id));
      live = now;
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
          };
          tk.set(x.id, j);
          // ended before this page saw it: its frames not landed to retry
          // (a preview this page streams: its end is handled below)
          if (ended(x.state) && !(x.kind === "preview" && sv.live)) {
            j.closed = 1;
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
        // the preview stays running here until its last line is fed
        if (j.kind !== "preview" || !ended(x.state)) j.state = x.state;
        if (/running|waiting/.test(x.state)) follow(j);
        if (x.state === "waiting") answer(j);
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
      for (const f of frames) badge(f);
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
    r.insertCell().textContent = x.state + (x.reason ? ": " + x.reason : "");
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
    for (const f of frames) badge(f);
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
  if (w[1] === "file") {
    const m = t.match(/[\\/]([^\\/]+)[\\/]([^\\/]+)\.raw$/);
    if (m && m[1] === cur && WIN.test(m[2]) && ctl()) land(m[2]);
    return;
  }
  if (!j || cur !== j.strip && j.strip !== undefined) return;
  if (w[1] === "lines") {
    const [k, n] = w[2].split("/").map(Number);
    $("pb").style.width = ((k / n) * 100).toFixed(1) + "%";
    st(what(j) + " · line " + k + "/" + n);
    if (j.kind === "preview" && ctl()) liveGrow(n);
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
      thumbs(nw);
      jobs();
      if (nw.includes(sel)) pick(sel);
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
  for (const f of frames) badge(f);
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
    for (let k = j.sharp.length + 1; k <= j.crops; k++) {
      const f = F(j.name + "_f" + k + ".raw"),
        [raw, cal, txt, faul] = await Promise.all([
          get(f, 1),
          get(f + ".cal", 1),
          get(f + ".txt"),
          get(f + ".faul", 1),
        ]);
      if (s !== cur) return;
      if (!raw || !cal || !txt)
        throw new Error(j.name + "_f" + k + ".raw: files missing");
      const r = await ft("sweepAdd", offs[k - 1], raw, cal, txt, faul);
      j.sharp.push([offs[k - 1], r.sharp]);
      fz.push([offs[k - 1], r.sharp]);
      plot();
    }
    keep(j);
    const d = await ft("sweepDecide", n, win.ppi, win.bin),
      P = "/api/tasks/" + j.id + "/focus";
    if (d.offset != null) {
      await api(P, { method: "PUT", body: JSON.stringify({ offset: d.offset }) });
      j.answered = 1;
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
      await api(S("strip.focus"), {
        method: "PUT",
        body:
          "offset = " +
          d.offset +
          "\nscale = " +
          win.ppi * win.bin +
          "\nwhen = " +
          new Date().toISOString().slice(0, 19) +
          "Z\n",
      });
      await stats(j, d.stats);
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
        for (const f of frames) badge(f);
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
  x.fillStyle = "#171311";
  x.fillRect(0, 0, W, H);
  if (h) {
    x.fillStyle = "#7fd17f26";
    x.fillRect(X(fzAt[0] - h), P, X(fzAt[0] + h) - X(fzAt[0] - h), H - 2 * P);
  }
  x.lineWidth = d;
  x.strokeStyle = "#ff9a1f88";
  x.beginPath();
  [...fz]
    .sort((p, q) => p[0] - q[0])
    .forEach((p, i) =>
      i ? x.lineTo(X(p[0]), Y(p[1])) : x.moveTo(X(p[0]), Y(p[1])),
    );
  x.stroke();
  x.fillStyle = "#ff9a1f";
  for (const p of fz) {
    x.beginPath();
    x.arc(X(p[0]), Y(p[1]), 2.5 * d, 0, 7);
    x.fill();
  }
  if (fzAt) {
    const m = X(fzAt[0]);
    x.strokeStyle = "#7fd17f";
    x.beginPath();
    x.moveTo(m, P);
    x.lineTo(m, H - P);
    x.stroke();
  }
}

// downloads
function save(name, bytes, type) {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([bytes], { type }));
  a.download = name;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 6e4);
}
async function download() {
  const n = sel;
  if (!landed.includes(n)) return;
  try {
    st("printing frame " + n + " …");
    const r = await ft("jpeg", n),
      nm = (await ft("name", n)) || autoName(n);
    save(nm + ".jpg", r.jpg, "image/jpeg");
    save(nm + ".jpg.txt", r.text, "text/plain");
    st("");
  } catch (e) {
    st(e.message, 1);
  }
}
async function zipAll() {
  try {
    st("printing every frame …");
    save(cur + ".zip", await ft("zip", cur), "application/zip");
    st("");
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
};
const preset = () => (KEYMAPS[ls("keys")] ? ls("keys") : "qwerty");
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
  for (const [key, a] of Object.entries(Object.assign({}, COMMON, m)))
    (by[a] = by[a] || []).push(
      key.length > 1 ? key[0].toUpperCase() + key.slice(1) : key.toUpperCase(),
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
  };
  $("kx").onclick = keymap;
  k.hidden = false;
}
function onKey(e) {
  if (
    location.hash.slice(1, 3) !== "s=" ||
    e.ctrlKey ||
    e.metaKey ||
    e.altKey ||
    $("dlg").open
  )
    return;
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
  zoomed = !zoomed;
  $("bw").className = zoomed ? "z" : "";
  $("zm").textContent = zoomed ? "fit" : "1:1";
  bigPrint = null;
  await drawBig();
}

function wire() {
  $("live").onclick = (e) => {
    const c = $("live"),
      r = c.getBoundingClientRect(),
      x = ((e.clientX - r.left) * c.width) / r.width,
      y = ((e.clientY - r.top) * c.height) / r.height;
    const f = frames.find(
      (f) => x >= f.x && x <= f.x + f.w && y >= f.y && y <= f.y + f.h,
    );
    if (f) pick(f.n);
  };
  const b = $("big");
  b.onpointerdown = onDown;
  b.onpointermove = onMove;
  b.onpointerup = onUp;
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
  $("dl").onclick = download;
  $("all").onclick = zipAll;
  $("tc").onclick = cancelStart;
  $("clr").onclick = clearQ;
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
    if (sel && !zoomed) {
      bigPrint = null;
      drawBig();
    }
  });
}
