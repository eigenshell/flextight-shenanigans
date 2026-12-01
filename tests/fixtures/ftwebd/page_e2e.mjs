// SPDX-License-Identifier: GPL-2.0-or-later
// The page end to end in a headless Chromium (DevTools protocol over
// node's WebSocket; node >= 22): a user's choices, keys and drags against
// ftwebd on its fake scanner (ftwebd_fake), through tests/test_page.py's
// proxy (the tasks' data streams passed record by record: paced where a
// test needs a slow stream, focus crops given a known peak, holds and
// cuts), each frame's files written to the picked folder. tests/test_page.py
// checks them.
//
//   node page_e2e.mjs <chromium>
//
// One Chromium for the whole run: each line on stdin is a run, a JSON
// object {id, url, dl, mode, hold, gate} (url: http://127.0.0.1:port/,
// dl: the screenshot dir, hold: the hold file, gate: the gate file),
// done in a fresh browser context (its own storage and OPFS, as a fresh
// profile) disposed after. Runs go on at once (tests/test_page.py says
// how many), each its own state (an AsyncLocalStorage store); each
// answers one JSON line on stdout as it ends, {"id", "out": ...} or
// {"id", "err": the stack}.
//
// Prints one JSON line. Modes:
// full: landing, SCAN, the review while the preview streams, a crop,
//   the windows posted per window (frames 1, 2, 3 peek: each its own
//   window and focus search, the page answers them; {5, 6} at the
//   prior), each frame's files, a rescan.
// replay: frame 1 judged while the preview streams, the page reloaded
//   (its records replayed from OPFS, the rest pulled from their count),
//   the preview's end, its OPFS file saved; then (out.again) Preview
//   again: the ended preview dropped, a second one streamed.
// reopen: the preview's end, the strip opened again from the landing
//   and by a reload: read from OPFS, nothing pulled again; then
//   (out.missing) OPFS cleared, a reload: "scan data is on another
//   browser: rescan".
// batch: the queue: a sweep held and stopped; windows queued behind
//   another strip's waiting task; unconfirm (DELETE + re-post); a
//   reload; Clear; the rest landing.
// fail: the window does not come (the proxy drops it): every retry gone,
//   said; the box keeps the task (no DELETE: a reload goes on).
// viewer: a second tab (another device) watches, takes over (the first
//   tab's job ends), restarts from failed.
// live: the live bar's rows while the preview scans, Invert on and off
//   while it streams (the strip in so far), left on to its end, then off
//   and on again.
// landing: out.outrows: card C, the library's rows (no scan); out.look:
//   see look below.
// library (no scan): library.js on libraries built in OPFS, one per row
//   of the spec's altered-folders table, and its writes (see library).
// libviewer (no scan): the library's viewer (#lib, viewer.js) on a
//   library made of ftdev's files (lib: the folder test_page.py made):
//   browsing (no raw read), Render (the raw once, in bands), a raw
//   edited at its size rendered as it is (a v1 scan.json written back
//   as v3), a deleted JPEG made again, a newer scan read only (see
//   libviewer).
// mapok / mapsearch: the map seeded for frame 1's window (its holder +
//   bucket's history: one search at 0), the peek switch on, frame 1
//   alone confirmed: its focus search from 0 (spec 2026-11-25): two
//   crops that agree (mapok: in focus there), or a third past the higher
//   one and the bracketed peak (mapsearch). mapok then reloads: frame 1
//   planned again has its own band's reference (one crop, from the
//   scan's focus).
// mapnear: mapok with the history stored at the bucket 50 above only
//   (the nearest): the search from it, its result stored at the
//   window's own.
// dustpv: dust removal on the preview (see dustpv).
// peekoff: nothing in the map, the peek switch off (every other mode
//   turns it on in scan()): frame 1's window at 0, no crops.
// edge: nothing in the map, frame 1 alone: its sweep rises to the end
//   of the reach: "focus calibration required", not scanned.
// speed: frames 1 and 2 in one window, the rest skipped; worker calls
//   counted by op while it is written and while the page is used
//   (clicks, turn, picks, the strip bar).
// edits: the free-form edits end to end (tests/test_page.py
//   test_page_frames): a drawn frame, split and merge with both presets
//   and the buttons, undo and redo before anything is scanned, the cap,
//   a frame drawn inside a queued window's own task, the half frame's
//   JPEG, the reload and the dropped stack.
// look (in landing): the landing and the review after the preview's end at 1280 x 800
//   and 390 x 844, each screenshot into the screenshot dir (for a human
//   look), and its measures (side scroll, the rail, tap targets, the
//   beds, the state tag, reduced motion).
// livestop: frame 1's window held a quarter in (the gate); Stop while
//   its files are being written: the folder's files aborted, none left.
// qsswitch: another strip opened while frame 1's files open (its
//   dngBegin held): no file left, the engine's frame 1 free again.
import { spawn } from "node:child_process";
import { mkdtempSync, readFileSync, readdirSync, existsSync, rmSync, writeFileSync, appendFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { createInterface } from "node:readline";
import { AsyncLocalStorage } from "node:async_hooks";

const [chrome] = process.argv.slice(2);
// the run's own (each stdin line one, several at once): {url, dl, mode,
// hold, gate, lib} as given, ctx its browser context, sid its first tab
const run0 = new AsyncLocalStorage();
const R = () => run0.getStore();
// the gate (tests/test_page.py run_page gate=): a stream held by the
// proxy while the file exists; released once what is watched mid-stream
// was seen, armed again for the next stream
const release = () => rmSync(R().gate, { force: true });
const arm = () => writeFileSync(R().gate, "");
const prof = mkdtempSync(join(tmpdir(), "ftweb-e2e-"));
// WebGPU (the page's noise reduction, dust removal): on SwiftShader (the
// CPU), the same everywhere; FT_TEST_GPU=1: on the machine's GPU (GL
// through ANGLE on EGL, WebGPU on Vulkan; tests/test_gpu.py's flags)
const WEBGPU = process.env.FT_TEST_GPU === "1"
  ? ["--enable-unsafe-webgpu", "--ignore-gpu-blocklist", "--use-gl=angle",
     "--use-angle=gl-egl", "--enable-features=Vulkan"]
  : ["--disable-gpu", "--enable-unsafe-webgpu"];
const proc = spawn(chrome, ["--headless=new", "--remote-debugging-port=0",
  "--user-data-dir=" + prof, "--no-first-run", "--no-default-browser-check",
  "--window-size=1100,900", ...WEBGPU,
  // runs at once, each its own window: none throttled as hidden or
  // in the background (timers, rendering)
  "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
  "--disable-backgrounding-occluded-windows",
  // Chrome will not sandbox itself as root (CI containers run as root)
  ...(process.getuid?.() === 0 ? ["--no-sandbox"] : []), "about:blank"],
  // stderr through: the test shows it when Chrome never comes up
  { stdio: ["ignore", "ignore", "inherit"] });
// stopped (a hung run): Chrome goes too
process.on("SIGTERM", () => {
  proc.kill();
  rmSync(prof, { recursive: true, force: true });
  process.exit(1);
});
const sleep = ms => new Promise(r => setTimeout(r, ms));
let ws, seq = 0;
// events: the network requests of the tabs that enable Network (by
// sessionId), the only events read
const pending = new Map(), events = [];

async function connect() {
  const f = join(prof, "DevToolsActivePort");
  for (let i = 0; i < 200 && !existsSync(f); i++) await sleep(50);
  const [port, path] = readFileSync(f, "utf8").split("\n");
  ws = new WebSocket("ws://127.0.0.1:" + port + path);
  await new Promise((y, n) => { ws.onopen = y; ws.onerror = n; });
  ws.onmessage = m => {
    const d = JSON.parse(m.data);
    if (d.id && pending.has(d.id)) {
      const [y, n] = pending.get(d.id);
      pending.delete(d.id);
      d.error ? n(new Error(JSON.stringify(d.error))) : y(d.result);
    } else if (d.method === "Network.requestWillBeSent") events.push(d);
  };
}
const cdp = (method, params = {}, sessionId) => new Promise((y, n) => {
  pending.set(++seq, [y, n]);
  ws.send(JSON.stringify({ id: seq, method, params, sessionId }));
});

// a tab: its own session (sessionStorage: its own token, as another
// device would have)
async function tab() {
  const { targetId } = await cdp("Target.createTarget", { url: "about:blank",
    browserContextId: R().ctx, newWindow: true, width: 1100, height: 900 });
  const { sessionId } = await cdp("Target.attachToTarget", { targetId, flatten: true });
  await cdp("Runtime.enable", {}, sessionId);
  await cdp("Page.enable", {}, sessionId);
  return sessionId;
}
async function ev(expr, s = R().sid) {
  const r = await cdp("Runtime.evaluate", { expression: expr, awaitPromise: true,
                                            returnByValue: true }, s);
  if (r.exceptionDetails) throw new Error(expr + ": " + JSON.stringify(r.exceptionDetails));
  return r.result.value;
}
// expr once the page's queue table is fresh (review.js qt: made by the
// engine a worker away after each change)
const fresh = (expr) => "(async()=>{while(qStale())await qSync();return " + expr + "})()";
async function until(expr, what, ms = 60000, s = R().sid) {
  // an expression that throws (the page still coming up) is not yet
  let thrown = "";
  for (let t = 0; t < ms; t += 100) {
    const v = await ev(expr, s).catch(e => { thrown = e.message; return false; });
    if (v) return v;
    await sleep(100);
  }
  const st = await ev('(document.getElementById("rst")||document.getElementById("st")).textContent', s);
  const log = await ev('(document.getElementById("log")||{}).textContent', s);
  const dbg = await ev('(async()=>JSON.stringify({tk:[...tk.values()].map(j=>({id:j.id,kind:j.kind,name:j.name,state:j.state,closed:j.closed,srv:j.srv,td:j.td?{st:j.td.state,why:j.td.why,retry:j.td.retry,parts:Object.keys(j.td.parts).map(k=>[k,j.td.parts[k].n,j.td.parts[k].lines,j.td.parts[k].whole])}:null})),landed,dec,q:await api("/api/tasks").catch(e=>String(e)),fz:typeof fzAt!=="undefined"?fzAt:null,qsw:(document.getElementById("qsw")||{}).textContent,failed:typeof failed==="object"?[...failed]:null,wr:typeof wrOn==="object"?[...wrOn.keys()]:null}))()', s).catch(e=>String(e));
  throw new Error("timed out: " + what + " (status: " + st + ")\n" + thrown.slice(0, 400) + "\nDBG " + dbg + "\n" + String(log).slice(-800));
}
// a reload: on once the new document runs (the old one's globals gone;
// evaluations fail while it navigates). The library's words (FSA), if
// the tab had them, given to the new document before its scripts run
// (fsa: the library itself is OPFS's, its files carried over, its handle
// in IndexedDB); query: its permission until asked (U21: "prompt", as
// Chrome after a reload)
async function reload(s = R().sid, query = "granted") {
  if ((R().fsa || {})[s]) await fsa(query, "granted", "", s, false);
  await ev("window.__stale=1", s);
  await cdp("Page.reload", {}, s);
  for (let t = 0; t < 30000; t += 50) {
    if (await ev('!window.__stale && document.readyState !== "loading"', s).catch(() => false))
      return;
    await sleep(50);
  }
  throw new Error("timed out: reload");
}
const key = (k, s = R().sid) => ev('dispatchEvent(new KeyboardEvent("keydown",{key:' + JSON.stringify(k) + '}))', s);
const mouse = (type, x, y) => cdp("Input.dispatchMouseEvent", { type, x, y, button: "left",
  buttons: type === "mouseReleased" ? 0 : 1, clickCount: 1 }, R().sid);
// drag the selected frame's right edge left by dx css px in the large view
async function dragRight(dx) {
  const [x, y] = await ev('(()=>{const S=toScreen(frame(sel)),c=document.getElementById("big"),' +
    'r=c.getBoundingClientRect(),k=r.width/c.width;return [r.left+(S.x+S.w)*k,r.top+(S.y+S.h/2)*k]})()');
  await mouse("mousePressed", x, y);
  for (let i = 1; i <= 5; i++) await mouse("mouseMoved", x - dx * i / 5, y);
  await mouse("mouseReleased", x - dx, y);
}
// the open scan's scan.json as the library has it (lib/scans/<cur>/,
// parsed; null: none), read as written; SCAN_NOW: the page's pending save
// written first (review.js scanFlush) and its write through; scanHas: a
// test on it (s the scan, F(n) its frame n, {} when none)
const SCAN_JSON = '(async()=>{try{const d=await (await (await (await navigator.storage.getDirectory())' +
  '.getDirectoryHandle("lib")).getDirectoryHandle("scans")).getDirectoryHandle(cur);' +
  'return JSON.parse(await (await (await d.getFileHandle("scan.json")).getFile()).text())}catch(e){return null}})()';
const SCAN_NOW = '(async()=>{await scanFlush();await (scanChains.get(cur)||Promise.resolve()).catch(()=>{});' +
  'return ' + SCAN_JSON + '})()';
const scanHas = (test) => SCAN_JSON + '.then(s=>{if(!s)return false;const F=n=>s.frames.find(f=>f.n===n)||{};' +
  'return !!(' + test + ')})';
const scanNow = (s = R().sid) => ev(SCAN_NOW, s);
// frame n's decision, its clicks and turn, as scanHas tests them
const decIs = (n, d) => scanHas('F(' + n + ').decision===' + JSON.stringify(d));
const printIs = (n, cmyd, rotate) => scanHas('F(' + n + ').cmyd.join(" ")===' + JSON.stringify(cmyd) +
  '&&F(' + n + ').rotate===' + rotate);
// this browser's OPFS (stream.js: strips/<strip>/<name>@<boot>.<id>.rec): a
// strip's task files [{name, size, end}] (end: its last whole record is
// END), and one task's file saved whole into the screenshot dir (its path,
// null when there is none), read from the page in 3 MB slices
const OPFS_DIR = s => '(await (await navigator.storage.getDirectory()).getDirectoryHandle("strips")).getDirectoryHandle(encodeURIComponent(' + JSON.stringify(s) + '))';
const opfsLs = s => `(async()=>{const r=[];let d;try{d=await ${OPFS_DIR(s)}}catch(e){return r}
 for await(const [n,h] of d.entries()){let b;try{b=new Uint8Array(await (await h.getFile()).arrayBuffer())}catch(e){r.push({name:decodeURIComponent(n),size:-1,end:false});continue}
 const v=new DataView(b.buffer);let at=0,t=0;while(at+9<=b.length){const k=v.getUint32(at+5,true);if(at+9+k>b.length)break;t=b[at];at+=9+k}
 r.push({name:decodeURIComponent(n),size:b.length,end:t===5})}return r})()`;
async function opfsSave(s, name, key) {
  const n = await ev(`(async()=>{let d;try{d=await ${OPFS_DIR(s)}}catch(e){return -1}
    for await(const [k,h] of d.entries())if(k.startsWith(encodeURIComponent(${JSON.stringify(name)})+"@")){window.__of=new Uint8Array(await (await h.getFile()).arrayBuffer());return __of.length}
    return -1})()`);
  if (n < 0) return null;
  const f = join(R().dl, "opfs-" + key + ".rec");
  writeFileSync(f, "");
  for (let at = 0; at < n; at += 3 << 20)
    appendFileSync(f, Buffer.from(await ev(`(()=>{const b=__of.subarray(${at},${at + (3 << 20)});let t="";for(let i=0;i<b.length;i+=32768)t+=String.fromCharCode.apply(null,b.subarray(i,i+32768));return btoa(t)})()`), "base64"));
  await ev("window.__of=null");
  return f;
}
// this strip's window tasks as the page holds them: [id, state, frames, name]
const tasksNow = '[...tk.values()].filter(j=>j.kind!=="preview").map(j=>[j.id,j.state,j.frames,j.name]).sort((a,b)=>a[0]-b[0])';
// the states drawn on the strip bar's frame boxes, and their labels
// (number and state word) as drawn, per frame
const badges = ns => ev("[" + ns + '].map(n=>marks.find(m=>m.n===n).state)');
const labels = () => ev("marks.map(m=>m.text)");
const markIs = (n, s) => 'marks.some(m=>m.n===' + n + '&&m.state===' + JSON.stringify(s) + ')';
const pick = async n => { await ev("pick(" + n + ")"); await until("sel === " + n, "frame " + n); };
// the landing, its output rows read
async function bare() {
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('document.getElementById("oq-say") && document.getElementById("oq-say").textContent', "landing and output rows");
}
// the library folder: a real FileSystemDirectoryHandle (the type the
// picker returns) in this context's OPFS, lib/ (the spools live under
// strips/): nested folders, iteration, staged createWritable,
// removeEntry; it clones into IndexedDB, so the remembered-library path
// runs for real. showDirectoryPicker answers OPFS's __pick folder (made
// when missing; another name: a re-pick), __picked counts. OPFS always
// grants, so the permission words are set here on FileSystemHandle's
// prototype: query/request (__perm; __queried and __requested count the
// asks; a granted request turns query to "granted", as Chrome does).
// Each file's writes are seen by wrapping createWritable (n: its path in
// its library folder, by resolve()): __calls counts each file's write
// calls, __writes all those that got through fail (a statement run first
// inside each write), __aborts the aborts; __closed[n] says, at its close,
// whether a share window's data was still coming; __open / __peak: a
// file's writables open now / at most at once. Once per document; given
// again it sets the words, fail and the picker only.
const FSA = (query = "granted", request = "granted", fail = "") =>
  `(()=>{window.__perm=${JSON.stringify([query, request])};
  window.__fail=async(n)=>{${fail}};
  Object.defineProperty(window,"showDirectoryPicker",{
    value:async()=>{window.__picked++;
      return (await navigator.storage.getDirectory()).getDirectoryHandle(window.__pick,{create:true})},
    writable:true,configurable:true});
  if (window.__fsa) return;
  window.__fsa=1;window.__pick="lib";window.__picked=0;window.__queried=0;
  window.__requested=0;window.__writes=0;window.__aborts=0;
  window.__calls={};window.__closed={};window.__open={};window.__peak={};
  const H=FileSystemHandle.prototype;
  H.queryPermission=async function(){window.__queried++;return window.__perm[0]};
  H.requestPermission=async function(){
    window.__requested++;
    if (window.__perm[1]==="granted") window.__perm[0]="granted";
    return window.__perm[1];
  };
  const F=FileSystemFileHandle.prototype,cw=F.createWritable;
  F.createWritable=async function(o){
    const p=await (await navigator.storage.getDirectory()).resolve(this),
      n=p?p.slice(1).join("/"):"?",w=await cw.call(this,o),
      wr=w.write.bind(w),cl=w.close.bind(w),ab=w.abort.bind(w);
    window.__open[n]=(window.__open[n]||0)+1;
    window.__peak[n]=Math.max(window.__peak[n]||0,window.__open[n]);
    w.write=async b=>{await window.__fail(n);window.__writes++;
      window.__calls[n]=(window.__calls[n]||0)+1;return wr(b)};
    w.close=async()=>{await cl();window.__open[n]--;
      window.__closed[n]=typeof tk==="object"&&[...tk.values()].some(j=>j.kind==="share"&&j.td&&j.td.state==="open")};
    w.abort=async r=>{window.__aborts++;window.__open[n]--;return ab(r)};
    return w;
  };
})()`;
// FSA in a tab: given to each new document before its scripts run (a
// reload, a navigation) and, with now, to the one there
async function fsa(query = "granted", request = "granted", fail = "", s = R().sid, now = true) {
  const ids = R().fsa || (R().fsa = {});
  if (ids[s]) await cdp("Page.removeScriptToEvaluateOnNewDocument", { identifier: ids[s] }, s);
  ids[s] = (await cdp("Page.addScriptToEvaluateOnNewDocument",
                      { source: FSA(query, request, fail) }, s)).identifier;
  if (now) await ev(FSA(query, request, fail), s);
}
// the library's files now (OPFS lib/, or name): {path: {size, text}}
// by path (text: the .txt and .json files'); Chrome's *.crswap among them
// while a write is staged
const LIB_LS = (name = "lib") => `(async()=>{const r={};
  const walk=async(d,at)=>{for await(const [n,h] of d.entries()){
    if(h.kind==="directory"){await walk(h,at+n+"/");continue}
    const f=await h.getFile();r[at+n]={size:f.size,text:/\\.(txt|json)$/.test(n)?await f.text():""}}};
  let d;try{d=await (await navigator.storage.getDirectory()).getDirectoryHandle(${JSON.stringify(name)})}catch(e){return r}
  await walk(d,"");return Object.fromEntries(Object.entries(r).sort((a,b)=>a[0]<b[0]?-1:1))})()`;
const LIB_NAMES = LIB_LS() + ".then(r=>Object.keys(r))";
// every window's writer through its frames (review.js wrFin)
const WR_IDLE = "Promise.all([...wrFin.values()])";
// a library file's bytes, base64 (null: none), read in slices
const fileB64 = (n, name = "lib") => ev(`(async()=>{try{
  let d=await (await navigator.storage.getDirectory()).getDirectoryHandle(${JSON.stringify(name)});
  const p=${JSON.stringify(n)}.split("/");for(const x of p.slice(0,-1))d=await d.getDirectoryHandle(x);
  const u=new Uint8Array(await (await (await d.getFileHandle(p[p.length-1])).getFile()).arrayBuffer());
  let s="";for(let i=0;i<u.length;i+=8192)s+=String.fromCharCode.apply(null,u.subarray(i,i+8192));
  return btoa(s)}catch(e){return null}})()`);
// worker calls by op (and op:frame), sends and replies in order, and
// streamFeed buffers moved by a transfer: counted in the page (the
// worker's postMessage wrapped, its transfer list passed on)
const COUNT = `window.__ops||(()=>{window.__ops={};window.__seq=[];const op={};
const p=W.postMessage.bind(W),o=W.onmessage;
W.postMessage=(m,t)=>{op[m.id]=m.op;const c=k=>__ops[k]=(__ops[k]||0)+1;c(m.op);
if(m.a&&typeof m.a[0]==="number")c(m.op+":"+m.a[0]);__seq.push(">"+m.op);p(m,t||[]);
if(m.op==="streamFeed"){c("feeds");if(m.a[0].byteLength===0)c("moved")}};
W.onmessage=e=>{__seq.push("<"+op[e.data.id]);o(e)}})()`;
const OPS0 = '(Object.keys(__ops).forEach(k=>delete __ops[k]),__seq.length=0)';
const OPS = '({...__ops})';
// nothing in flight: no worker call, no render, no prefetch
const IDLE = 'calls.size===0&&!(typeof render==="object"&&render.busy)' +
  '&&!(typeof pre==="object"&&(preBusy||pre.length))';
// the page's api calls counted: __in in flight, __last the latest start
// or end (wrapped again over a test's own api swap)
const APIN = 'api.__n||(()=>{const a=api;window.__in=window.__in||0;window.__last=Date.now();' +
  'api=(...x)=>{__in++;__last=Date.now();return a(...x).finally(()=>{__in--;__last=Date.now()})};api.__n=1})()';
// quiet: IDLE, no api call in flight, none started or ended for ms (the
// page's debounced saves, 200-300 ms, have gone out and come back)
async function quiet(ms = 700, max = 60000) {
  await ev(APIN);
  const t0 = await ev("Date.now()");
  await until(IDLE + "&&__in===0&&Date.now()-Math.max(__last," + t0 + ")>=" + ms, "quiet", max);
}

// a Screen Wake Lock in the page: __wake counts its asks (req), its
// releases (rel) and whether one is held
const WAKE = '(()=>{window.__wake={req:0,rel:0,held:0};Object.defineProperty(navigator,"wakeLock",{configurable:true,value:{request:async()=>{__wake.req++;__wake.held=1;const s={_l:[],addEventListener(e,f){s._l.push(f)},release:async()=>{__wake.rel++;__wake.held=0;s._l.forEach(f=>f())}};return s}}})})()';
// the modes without a peek (no focus crops: each window one scan)
const NOPEEK = ["peekoff", "slowfolder", "short", "recover"];
// the landing page, SCAN, the review: the live bar and frame 1 while the
// preview streams (the proxy paces its raw)
async function scan(out) {
  // headless Chromium exposes showDirectoryPicker but no picker: the
  // library is OPFS's lib/ (FSA, there from the page's first script);
  // tests/test_page.py reads its files
  await fsa("granted", "granted", "", R().sid, false);
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('document.querySelectorAll("#res .res").length === 8 && document.getElementById("em").options.length > 0', "landing");
  // Screen Wake Lock stubbed: its asks and releases counted (__wake)
  await ev(WAKE);
  // no library at first: chosen (an empty folder) and created before SCAN
  await until('!!document.getElementById("oq-choose")', "library rows");
  // (look: the landing run's, already one)
  await ev('document.getElementById("oq-choose").click()');
  await until('!document.getElementById("oq-create").hidden || outReady()', "library chosen");
  if (!(await ev("outReady()"))) await ev('document.getElementById("oq-create").click()');
  await until('outReady() && !document.getElementById("scan").disabled', "library created");
  out.res = await ev('[...document.querySelectorAll("#res .res")].map(b=>b.textContent)');
  out.holder = await ev('document.getElementById("holder").selectedOptions[0].textContent');
  // the recent scans' table (card E) from the library once it is open
  // (later than the rest under load): a new library has none
  await until('/no scans yet/.test(document.getElementById("recent").textContent)', "recent scans", 30000);
  out.recent = await ev('document.getElementById("recent").textContent');
  out.token = await ev("tok");
  await ev('document.querySelector("#res .res[data-ppi=\\"1220\\"]").click()');
  out.picked = await ev('[choice.ppi, document.querySelector("#res [aria-pressed=true]").dataset.ppi]');
  // the windows scan at 525 ppi (the preview's, the optics' lowest; no
  // button offers it): the page's pipeline on a fifth of 1220's pixels
  await ev("pickRes(525)");
  // the holder type (the focus map's key), remembered per browser
  await ev('(()=>{const h=document.getElementById("holder");h.value="24x217";h.dispatchEvent(new Event("change"))})()');
  // the peek switch on (the modes that sweep a holder never measured);
  // the NOPEEK modes leave it off (the default)
  if (!NOPEEK.includes(R().mode)) await ev('ls("peek","1");document.getElementById("peek").checked=true');
  // the JPEG box on: the modes that check JPEGs keep them; slowfolder
  // writes the DNG alone
  await ev('(()=>{const j=document.getElementById("oq-jpeg");j.checked=' + (R().mode !== "slowfolder") + ';j.dispatchEvent(new Event("change"))})()');
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  out.strip = await ev("cur");
  await until('typeof lv === "object" && lv.line > 0', "live rows", 30000);
  await until('frames.length >= 1 && sel === 1 && document.getElementById("big").width > 0', "first frame", 30000);
  out.mid = await ev('({open: !!pvOpen(), frames: frames.length})');
  out.f1Mid = await ev("JSON.stringify(frame(1))");
}
const previewEnd = () => until('!pvOpen() && jobPut && frames.length === 6 && marks.length === 6', "preview end", 90000);

async function full(out) {
  // the windows' spools kept past their frames (the record checks read them)
  await ev("spoolKeep=1");
  // the scan waits for the last decision (the countdown restarts on each)
  await ev("startMs=1e9");
  // the scan as SCAN made it (read while the preview streams)
  out.scanFile = await ev(SCAN_JSON);
  // frame 1 (qwerty): C + C + M - (w w d), turn right (g), confirm (Enter)
  for (const k of ["w", "w", "d"]) await key(k);
  await until('[...document.querySelectorAll("#keys b")].map(b=>b.textContent).join() === "+2,-1,0,0"', "clicks");
  await key("g");
  await until(printIs(1, "2 -1 0 0", 90), "frame 1 saved");
  await key("Enter");
  await until(decIs(1, "confirmed"), "frame 1 confirmed");
  out.confirmedMid = await ev("!!pvOpen()");
  release();
  await until("sel === 2", "next frame");
  // frame 2 (dvorak): turn right (i), D + (') and a name, confirm
  await ev('localStorage.setItem("keys","dvorak")');
  await key("i");
  await key("'");
  await until('[...document.querySelectorAll("#keys b")].map(b=>b.textContent).join() === "0,0,0,+1"', "dvorak D+");
  await ev('(()=>{const n=document.getElementById("name");n.value="dog";n.dispatchEvent(new Event("change"))})()');
  await until(scanHas('F(2).name==="dog"&&F(2).cmyd.join(" ")==="0 0 0 1"&&F(2).rotate===90'), "frame 2 saved");
  await key("Enter");
  await until("sel === 3", "frame 3");
  // the preview's end: every frame, frame 1 as shown (locked), the
  // scan's job the page's own, its detected frames the stream's
  await previewEnd();
  out.f1End = await ev("JSON.stringify(frame(1))");
  out.state1 = await ev(fresh("stateOf(frame(1))"));
  out.labelsEnd = await labels();
  out.statesEnd = await ev(fresh("frames.map(f=>stateOf(f))"));
  out.noThumbs = await ev('!document.getElementById("thumbs") && !document.querySelector(".th")');
  out.previewJob = (await scanNow()).detected;
  // frame 3: a crop (its right edge dragged in), kept as the job's window
  await ev("pick(3)");
  out.before = (await scanNow()).job;
  await dragRight(40);
  await until(scanHas('s.job!==' + JSON.stringify(out.before)), "crop kept");
  out.after = (await scanNow()).job;
  await key("Enter");
  await until("sel === 4", "frame 4");
  // frames 5 and 6 without a peek (their own switch: m, both presets):
  // window {5, 6} carries window {1, 2, 3}'s offset
  await pick(5);
  await key("m");
  await until(scanHas('F(5).decision==="pending"&&F(5).ppi===525&&F(5).peek===0'), "5 no peek");
  out.panel5 = await ev('({ppi: document.getElementById("fppi").value, peek: document.getElementById("fpk").checked, off: document.getElementById("fppi").disabled})');
  await pick(6);
  await key("m");
  await until(scanHas('F(6).decision==="pending"&&F(6).ppi===525&&F(6).peek===0'), "6 no peek");
  // frame 6 (half) is an ordinary frame: confirmed, queued after 5 at the
  // strip's ppi, its JPEG px x own/36 on its long side
  out.halfBefore = (await badges([6]))[0];
  await key("Enter");
  await until(decIs(6, "confirmed"), "6 confirmed");
  out.halfState = (await badges([6]))[0];
  // 4 skipped (x), 5 confirmed: none pending, the scan starts
  await pick(4);
  await key("x");
  await until("sel === 5", "frame 5");
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent+" |band "+(fzAt&&fzAt[2]))).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})');
  await ev("window.plotted=0;{const p0=plot;plot=()=>{plotted=!document.getElementById(\"fz\").hidden||1;p0()}}");
  await ev("startMs=300");
  await key("Enter");
  await until('!document.getElementById("toast").hidden || [...tk.values()].some(j=>j.kind==="share")', "starting toast");
  // the screen held while a window scans
  await until('[...tk.values()].some(j=>j.kind==="share"&&j.srv==="running")', "a window running", 60000);
  out.wakeScan = await ev("({...__wake})");
  // frames 1, 2 and 3 peek: each its own window and search (nothing
  // saved: from the curve), the next planned from the last's result;
  // window {5, 6} at the prior
  await until('[...tk.values()].filter(j=>j.kind==="share").length === 4 && [1, 2, 3, 5].every(n=>landed.includes(n)) && [...tk.values()].every(j=>j.closed)', "windows landed", 180000);
  await ev(WR_IDLE);
  out.tasks = await ev('[...tk.values()].filter(j=>j.kind==="share").sort((a,b)=>a.id-b.id).map(j=>({id:j.id,name:j.name,body:j.body,keys:j.keys,state:j.state,src:j.src,scan:j.scan,step:j.step,more:j.more,found:j.found||null}))');
  // the scan once the windows landed (their frames' records, focus)
  out.scanLanded = await scanNow();
  out.map = await ev('get("/api/focusmap")');
  out.landed1 = await ev("landed.slice()");
  out.states = await ev(fresh("frames.map(f=>stateOf(f))"));
  out.labelsLanded = await labels();
  out.plot = await ev("!!plotted");
  // the live JPEGs of both windows (several frames open at once)
  await until('(document.getElementById("qsw").textContent.match(/wrote /g)||[]).length === 5', "live written", 60000).catch(() => {});
  await scanNow();
  out.live = { said: await ev('document.getElementById("qsw").textContent'),
               err: await ev('document.getElementById("qsw").classList.contains("err")'),
               files: await ev(LIB_NAMES) };
  out.dng1 = await fileB64("scans/" + out.strip + "/raw/01.dng");
  out.jpg1 = await fileB64("scans/" + out.strip + "/out/01.jpg");
  // frame 1's peek off for its rescan (its own setting can no longer
  // change once scanned): it scans at its prior, the map's base plus the
  // strip's deviation (its own search's result), no crops
  await ev("fpeek[1]=0");
  // a crop on a scanned frame asks; R: a rescan of that frame alone, its
  // own window (another name)
  await pick(1);
  await dragRight(20);
  await until('document.getElementById("dlg").open', "rescan dialog");
  out.question = await ev('document.getElementById("dq").textContent');
  await cdp("Input.dispatchKeyEvent", { type: "keyDown", key: "r", text: "r" }, R().sid);
  await until('[...tk.values()].filter(j=>j.kind==="share").length === 5', "rescan posted", 30000);
  await until('[...tk.values()].every(j=>j.closed) && !rescan.size', "rescan landed", 90000);
  // the scan's focus (the strip's measured frames) after the rescan
  out.focusFileEnd = (await scanNow()).focus;
  await ev(WR_IDLE);
  out.keymapText = await ev('(()=>{keymap();const t=document.getElementById("km").textContent;keymap();return t})()');
  out.rescanTask = await ev('[...tk.values()].filter(j=>j.kind==="share").sort((a,b)=>b.id-a.id).map(j=>({name:j.name,frames:j.frames,focus:j.body.focus,window:j.body.window}))[0]');
  out.landed = await ev("landed.slice()");
  out.seen = await ev("stSeen");
  // the scan at the end (frame 1 rescanned: its newer files, the older
  // ones gone, plan Q6), and the library's files
  out.scanLast = await scanNow();
  out.filesLast = await ev(LIB_NAMES);
  // the scan data as this browser keeps it (the box keeps none)
  out.opfs = (await ev(opfsLs(out.strip))).map(f => f.name);
  out.win1 = await opfsSave(out.strip, out.tasks[0].name, "win1");
  // nothing left to scan: the screen let go
  await until("!__wake.held", "wake lock released", 10000).catch(() => {});
  out.wakeEnd = await ev("({...__wake})");
}

async function replay(out) {
  await ev("startMs=1e9");
  await key("w");
  await until(printIs(1, "1 0 0 0", 0), "frame 1 clicked");
  await key("Enter");
  await until(decIs(1, "confirmed"), "frame 1 confirmed");
  out.confirmedMid = await ev("!!pvOpen()");
  out.pvJobMid = (await scanNow()).detected;
  // a reload while the preview still comes: its records so far replayed
  // from this browser's file (OPFS), the rest pulled from their count
  out.pvId = await ev('pvOpen().id');
  out.linesMid = await ev("lv.line");
  await reload();
  await until('typeof frames === "object" && frames.length >= 1 && frame(1) && !!pvOpen()', "replayed", 30000);
  release();
  await ev("startMs=1e9");
  out.f1After = await ev("JSON.stringify(frame(1))");
  out.state1 = await ev(fresh("stateOf(frame(1))"));
  out.clicks1 = await ev('ft("printGet",1)');
  await previewEnd();
  out.nf = await ev("frames.length");
  out.marksN = await ev("marks.length");
  const sc = await scanNow();
  out.job = sc.job;
  out.pvJob = sc.detected;
  out.f1End = await ev("JSON.stringify(frame(1))");
  // every line drawn once (none lost, none twice); the file whole
  out.linesEnd = await ev("lv.line");
  out.pvRecs = await opfsSave(out.strip, "strip", "pv");
  // then Preview again on this strip (out.again)
  await again(out.again = {});
}

// the strip opened again (the landing, then its review): its preview
// from this browser's file (OPFS), not pulled again; a mark in the
// proxy's heads between
async function reopen(out) {
  await previewEnd();
  out.pvId = await ev('[...tk.values()].find(j=>j.kind==="preview").id');
  out.nfBefore = await ev("frames.length");
  out.barBefore = await ev(barNow);
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden', "landing");
  await ev('fetch("/_proxy/mark")');
  await ev('location.hash="s="+encodeURIComponent(' + JSON.stringify(out.strip) + ')');
  await until('frames.length === 6 && pvImg && marks.length === 6', "reopened", 30000);
  out.nf = await ev("frames.length");
  // a reload too: the same, from the file
  await reload();
  await until('typeof frames === "object" && frames.length === 6 && pvImg && marks.length === 6', "reloaded", 30000);
  out.nfReload = await ev("frames.length");
  out.said = await ev('document.getElementById("rst").textContent');
  out.pvRecs = await opfsSave(out.strip, "strip", "pv");
  // then its data cleared from this browser (out.missing)
  await missing(out.missing = {}, out.strip);
}

// the strip's scan data gone from this browser (OPFS cleared, as on
// another browser): the reload says so, nothing read from the box
async function missing(out, strip) {
  await previewEnd();
  // the preview's file whole in OPFS (its END written) before it goes
  await until(opfsLs(strip) + ".then(r=>r.some(f=>f.end))", "preview kept");
  out.cleared = await ev('(async()=>{const r=await navigator.storage.getDirectory();await r.removeEntry("strips",{recursive:true});return true})()');
  await ev('fetch("/_proxy/mark")');
  await reload();
  await until('typeof frames === "object" && /another browser/.test(document.getElementById("rst").textContent)', "missing said", 30000);
  out.said = await ev('document.getElementById("rst").textContent');
  out.err = await ev('document.getElementById("rst").classList.contains("err")');
  out.nf = await ev("frames.length");
  out.opfs = await ev(opfsLs(strip));
}

// another strip's sweep (a label: Sancho keeps no folder), posted with
// this page's token: it waits for an answer nobody gives (up to 30 s),
// holding the queue's head
const BLOCK = '(async()=>{return (await post("/api/tasks",{strip:"zz-block",kind:"share",name:"blk",' +
  'window:{x:5000,y:5000,w:2000,h:1000,ppi:1000,bin:0},focus:{sweep:[-500,0,500],crop:{x:5000,y:5000,w:2000,h:500}},frames:[],then:"wait"})).id})()';

// a stored offset (o) for every holder + bucket the strip's frames plan
// at, alone or all together (the focus map, spec 2026-11-16): their
// windows carry it, no crops
const seedOffset = (o) => ev('(async()=>{const bs=new Set(),ns=frames.map(f=>f.n);' +
  'for(const g of [ns,...ns.map(n=>[n])]){await planFor(g);await ft("focusmapUse",fmHolder);' +
  'for(const t of await ft("tasks",cur))if(t.bucket)bs.add(t.bucket)}' +
  'await api("/api/focusmap",{method:"PUT",body:[...bs].map(b=>fmHolder+" "+b+" offset ' + o + ' 1 20261101\\n").join("")});' +
  'fm.ok=0;await mapBoot()})()');
async function batch(out) {
  await previewEnd();
  // the windows' spools kept (the landed one's file is checked)
  await ev("spoolKeep=1");
  await ev("startMs=200");
  // a sweep held (its crops do not come: the hold file), then Stop: its
  // frame to retry. Unread, its crops fill Sancho's ring: it stays
  // running (focusing), it never gets to wait for the answer
  writeFileSync(R().hold, "");
  await pick(1);
  await key("Enter");
  await until('task && task.state === "running" && task.kind === "share" && !document.getElementById("stop").disabled', "sweep running", 30000);
  out.stopOn = await ev(fresh('[document.getElementById("stop").disabled,stateOf(frame(1))]'));
  await ev('document.getElementById("stop").click()');
  await until(markIs(1, "retry"), "frame 1 to retry", 30000);
  out.stopped = await ev('[...tk.values()].filter(j=>j.kind==="share").map(j=>[j.state,j.reason])');
  rmSync(R().hold);
  // a stored offset from here on, the peek switch off: windows carry it
  // (no crops; with the peek on, the first would check it and hold the
  // windows after it behind its answer)
  await seedOffset(-300);
  // each frame's own peek off (m, rule 4: the landing's switch is only
  // the default of a frame not yet saved)
  for (const n of [1, 2, 4, 5]) {
    await pick(n);
    await key("m");
    await until(scanHas('F(' + n + ').peek===0'), n + " no peek");
  }
  // the queue's head held by another strip's waiting sweep
  out.blocker = await ev(BLOCK);
  await until('[...live].includes(' + out.blocker + ')', "blocker in", 20000);
  // 1 again (a retry), then 2: each its own window, queued
  await pick(1);
  await key("Enter");
  await until('jobOf(1) && jobOf(1).state === "queued"', "1 queued", 20000);
  await until("sel === 2", "frame 2");
  await key("Enter");
  await until('jobOf(2) && jobOf(2).state === "queued"', "2 queued", 20000);
  // 4 and 5 together: one window
  await ev("startMs=1500");
  await pick(4);
  await key("Enter");
  await until("sel === 5", "frame 5");
  await key("Enter");
  await until('jobOf(5) && jobOf(5).state === "queued"', "4, 5 queued", 20000);
  out.queued = await ev(tasksNow);
  out.bodyQueued = await ev("jobOf(5).body");
  out.badges = await badges([1, 2, 4, 5]);
  out.labelsQueued = await labels();
  // Backspace on 5: its window dropped, 4 sent again alone (re-planned)
  await ev("startMs=200");
  await pick(5);
  await key("Backspace");
  await until('jobOf(4) && jobOf(4).frames.join() === "4" && !jobOf(5)', "5 out", 20000);
  out.afterOut = await ev(tasksNow);
  out.badge5 = (await badges([5]))[0];
  // a frame of a running task: refused (Skip disabled, Stop offered)
  // is covered by the stop above; a reload: the queue rebuilt from the box
  await until(decIs(5, "pending"), "review kept");
  out.before = await ev(tasksNow + '.filter(x=>x[1]==="queued")');
  await reload();
  await until('typeof tk === "object" && marks.length === 6 && [...tk.values()].filter(j=>j.kind==="share"&&!j.closed).length === 3', "rebuilt", 30000);
  await ev("spoolKeep=1");
  await ev(COUNT);
  out.after = await ev(tasksNow + '.filter(x=>x[1]==="queued")');
  out.badgesAfter = await badges([1, 2, 4, 5]);
  out.bat = await ev('document.getElementById("bat").textContent');
  // Clear: the queued tasks dropped (box-wide: the blocker waits, not
  // queued), their frames to retry
  await until('!document.getElementById("clr").hidden', "clear shown");
  await ev('document.getElementById("clr").click()');
  await until(markIs(2, "retry"), "cleared", 20000);
  out.cleared = await badges([1, 2, 4]);
  out.labelsCleared = await labels();
  // Confirm on 2: sent again; the blocker deleted: it lands
  await ev("startMs=200");
  await pick(2);
  await key("Enter");
  await until('jobOf(2) && jobOf(2).state === "queued"', "2 again", 20000);
  await ev('api("/api/tasks/' + out.blocker + '",{method:"DELETE"})');
  await until('landed.includes(2) && !jobOf(2)', "2 landed", 60000);
  await ev(WR_IDLE);
  out.landed = await ev("landed.slice()");
  const ls = await ev(opfsLs(out.strip));
  out.opfs = ls.map(f => f.name);
  out.opfsWhole = ls.filter(f => f.end).map(f => f.name);
  out.scanEnd = await scanNow();
  out.ops = await ev(OPS);
}

async function fail(out) {
  await previewEnd();
  // the data stream's retries short (retry.js's are about 9 min)
  await ev("RETRY.waitsMs=Array(10).fill(100)");
  await seedOffset(0);
  // frame 1 alone (the window holds 1 and 2: 2 skipped)
  await ev("startMs=200");
  for (const n of [2, 3, 4, 5]) {
    await pick(n);
    await key("x");
  }
  await pick(1);
  await key("Enter");
  // the window's data lost (the stream given up): said, nothing wedged,
  // no rescan for it
  await until('/not written: /.test(document.getElementById("qsw").textContent)', "the lost window said", 90000);
  await ev(WR_IDLE);
  await sleep(500);
  out.bad = await ev('document.getElementById("qsw").textContent');
  out.landedFail = await ev("landed.slice()");
  out.restarted = await ev('!document.getElementById("toast").hidden || !!startT || [...tk.values()].filter(j=>j.kind==="share").length > 1');
  out.name = await ev('[...tk.values()].find(j=>j.kind==="share").name');
  out.tid = await ev('[...tk.values()].find(j=>j.kind==="share").id');
  // every retry gone: said in the status row; the task left on the box
  await until('/reload to go on/.test(document.getElementById("rst").textContent)', "the loss said", 30000);
  await sleep(500);
  out.said = await ev('document.getElementById("rst").textContent');
  out.state = await ev('(async()=>(await api("/api/tasks")).tasks.filter(t=>t.kind==="share").map(t=>[t.state,t.reason]))()');
  out.landed = await ev("landed.slice()");
}

// Preview again after a preview that ended: the ended task (it holds the
// name "strip") dropped first, then a second preview runs and streams
async function again(out) {
  await previewEnd();
  out.first = await ev('[...tk.values()].filter(j=>j.kind==="preview").map(j=>j.id)');
  // the second preview held mid-stream too
  arm();
  await ev('document.getElementById("again").click()');
  await until('[...tk.values()].some(j=>j.kind==="preview"&&!j.closed&&j.id!==' + out.first[0] + ') || /error|exists/i.test(document.getElementById("rst").textContent)', "second preview", 30000);
  out.said = await ev('document.getElementById("rst").textContent');
  await until('lv.line > 0 && frames.length >= 1', "second stream", 30000);
  out.midOpen = await ev("!!pvOpen()");
  release();
  await previewEnd();
  out.previews = await ev('get("/api/tasks").then(t=>JSON.parse(t).tasks.filter(x=>x.kind==="preview").map(x=>[x.id,x.name,x.state]))');
  out.nf = await ev("frames.length");
}

async function viewer(out) {
  await previewEnd();
  // tab A sends frame 1: its sweep held running (the crops held: unread,
  // they fill Sancho's ring)
  writeFileSync(R().hold, "");
  await ev("startMs=200");
  await pick(1);
  await key("Enter");
  await until('task && task.state === "running" && task.kind === "share"', "sweep running", 30000);
  // tab B (another device): a viewer; every request it makes recorded
  const b = await tab();
  await cdp("Network.enable", {}, b);
  // its library: this context's (one browser: the same IndexedDB and
  // OPFS), opened at its load
  await fsa("granted", "granted", "", b, false);
  await cdp("Page.navigate", { url: R().url + "#s=" + out.strip }, b);
  await until('typeof tk === "object" && !ctl() && document.querySelectorAll("#jobs tr").length > 1', "viewer", 30000, b);
  await until('/running/.test(document.getElementById("jobs").textContent)', "viewer's queue", 20000, b);
  out.viewerJobs = await ev('[...document.querySelectorAll("#jobs tr")].map(r=>[...r.cells].map(c=>c.textContent))', b);
  out.viewerSt = await ev('document.getElementById("rst").textContent', b);
  out.viewerTko = await ev('!document.getElementById("vw").hidden', b);
  out.viewerScan = await ev('(async()=>{try{await post("/api/tasks",{strip:cur,kind:"preview",name:"x",then:"home"});return "posted"}catch(e){return e.message}})()', b);
  await sleep(1500);
  out.viewerUrls = events.filter(e => e.sessionId === b && e.method === "Network.requestWillBeSent")
    .map(e => e.params.request.method + " " + new URL(e.params.request.url).pathname);
  // B takes over (confirmed): A's job ends, A watches; B writes into the
  // same library (remembered in this browser, open in B)
  await until("outReady()", "B's library open", 10000, b);
  await ev("window.confirm=()=>true", b);
  await ev('document.getElementById("tko").click()', b);
  await until('ctl() && typeof cur === "string" && cur === ' + JSON.stringify(out.strip), "B controls", 30000, b);
  await until("!ctl()", "A watches", 20000);
  // the held sweep stopped on the box (its scan ends a moment after the
  // take-over; B queues frame 1 again only after its countdown)
  await until('get("/api/tasks").then(t=>JSON.parse(t).tasks.some(x=>x.state==="stopped"))',
              "A's job ended", 20000, b);
  out.aSt = await ev('document.getElementById("rst").textContent');
  out.aTko = await ev('!document.getElementById("vw").hidden');
  out.aTasks = await ev('get("/api/tasks").then(t=>JSON.parse(t).tasks.map(x=>[x.name,x.state,x.reason]))', b);
  // B queues frame 1 again (confirmed, no DNG written: the scan.json A
  // left in this library); the crops come (the hold gone): B answers the
  // sweep, the frame is written
  await until('[...tk.values()].some(j=>j.kind==="share"&&!j.closed&&j.frames.includes(1))', "queued again", 60000, b);
  out.requeued = await ev(tasksNow, b);
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent)).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})', b);
  rmSync(R().hold);
  try {
    await until('landed.includes(1)', "B's frame written", 90000, b);
  } catch (e) {
    throw new Error(e.message + "\nB: " + (await ev('JSON.stringify([stSeen,[...tk.values()].map(j=>[j.id,j.name,j.srv,j.crops,j.sharp,!!j.body])])', b)));
  }
  await ev(WR_IDLE, b);
  out.bTasks = await ev(tasksNow, b);
  out.bScan = await scanNow(b);
  out.bFiles = await ev(LIB_NAMES, b);
  // Sancho's ledger as B reads it (this scan's records), and its run
  out.bLedger = await ev("ledgerOf(cur)", b);
  out.bBoot = await ev("lastQ.boot", b);
}

// the strip bar's pixels: drawn columns, the lit ones; frame 1's dense
// and thin halves (inside its box, clear of the stroke) and the whole sum
const barNow = `(()=>{const c=document.getElementById("live"),x=c.getContext("2d"),
  n=Math.min(lv.line||c.width,c.width),r={open:!!pvOpen(),n,w:c.width,h:c.height,
  pressed:(document.getElementById("inv")||{ariaPressed:null}).getAttribute?.("aria-pressed")};
  if(!n)return r;const d=x.getImageData(0,0,n,c.height).data;let lit=0,sum=0;
  for(let i=0;i<d.length;i+=4){const v=d[i]+d[i+1]+d[i+2];sum+=v;if(v>30)lit++}
  Object.assign(r,{lit,px:n*c.height,sum});const f=frame(1);
  if(f){const q=Math.floor(f.w/4),m=(x0,w)=>{const a=x.getImageData(Math.round(x0),
    Math.round(f.y+12),Math.round(w),Math.round(f.h-24)).data;let s=0;
    for(let i=0;i<a.length;i+=4)s+=a[i]+a[i+1]+a[i+2];return s/(a.length/4)};
    r.dense=m(f.x+q/2,q/2);r.thin=m(f.x+f.w-q,q/2)}return r})()`;

const invOn = 'document.getElementById("inv").getAttribute("aria-pressed")==="true" && invShown()',
  invOff = 'document.getElementById("inv").getAttribute("aria-pressed")==="false" && !invShown()';
async function live(out) {
  out.during = await ev(barNow);
  out.invDuring = await ev('(document.getElementById("inv")||{}).disabled');
  await ev(COUNT);
  // while the preview streams: the strip in so far printed, then off
  // (the bar as scanned) and on again, left on to the end
  await ev('document.getElementById("inv").click()');
  await until(invOn, "inverted while streaming", 30000);
  out.invLive = await ev(barNow);
  out.liveRows = await ev("inv.key");
  await ev('document.getElementById("inv").click()');
  await until(invOff, "plain while streaming");
  out.plainLive = await ev(barNow);
  await ev('document.getElementById("inv").click()');
  release();
  await previewEnd();
  out.feeds = await ev("[__ops.feeds||0,__ops.moved||0]");
  out.pvId = await ev('[...tk.values()].find(j=>j.kind==="preview").id');
  // the image's lines, its header's (the preview's data, stream.js)
  out.lines = await ev("sv.p ? +sv.p.kv.lines : 0");
  out.invAfter = await ev('document.getElementById("inv").disabled');
  await until(invOn + ' && inv.key.endsWith("|end")', "inverted at the end", 30000);
  out.stripPrints = await ev("__ops.stripPrint||0");
  out.inverted = await ev(barNow);
  await ev('document.getElementById("inv").click()');
  await until(invOff, "plain again");
  out.plain = await ev(barNow);
  await ev('document.getElementById("inv").click()');
  await until(invOn, "inverted again", 30000);
  await ev('document.getElementById("inv").click()');
  await until(invOff, "plain once more");
  out.back = await ev(barNow);
  // B2: on, off, on after the end prints nothing new (the end print is kept)
  out.togglePrints = (await ev("__ops.stripPrint||0")) - out.stripPrints;
  // another emulsion: one print more on the next toggle
  await ev('(async()=>{scan.stock="generic-bw";await ft("printEmulsion","generic-bw")})()');
  await ev('document.getElementById("inv").click()');
  await until(invOn + ' && inv.key.includes("|generic-bw|")', "inverted, generic-bw", 30000);
  out.emulsionPrints = (await ev("__ops.stripPrint||0")) - out.stripPrints;
  // the Print box: the films of the strip's own type, the papers of the
  // stock; each change saved in the scan and printed again (Invert on)
  await ev("filmCtrls()");
  const opts = (id) => '[...document.getElementById("' + id + '").options].map(o=>o.value)',
    pickOpt = (id, v) => '(()=>{const s=document.getElementById("' + id + '");s.value="' + v +
      '";s.dispatchEvent(new Event("change"))})()';
  out.films = await ev(opts("pfilm"));
  out.paperOff = await ev('document.getElementById("ppaper").disabled');
  const n0 = await ev("__ops.stripPrint||0");
  await ev(pickOpt("pfilm", "kodak-t-max-100"));
  await until(scanHas('s.stock==="kodak-t-max-100"'), "film saved");
  out.papers = await ev(opts("ppaper"));
  await ev(pickOpt("ppaper", "ilford-fb-grade-4"));
  await until(scanHas('s.stock==="kodak-t-max-100"&&s.look==="ilford-fb-grade-4"'), "paper saved");
  await until(invOn + ' && inv.key.includes("|kodak-t-max-100+ilford-fb-grade-4|")',
              "inverted on the paper", 30000);
  out.paperPrints = (await ev("__ops.stripPrint||0")) - n0;
}

// frame 1 confirmed, 2..5 skipped, the scan started
async function onlyFrame1() {
  await pick(1);
  await key("Enter");
  await until(decIs(1, "confirmed"), "frame 1 confirmed");
  for (const n of [2, 3, 4, 5]) {
    await pick(n);
    await key("x");
  }
  await ev("startMs=300");
  await ev("maybeStart()");
}
// speed: frames 1 and 2 confirmed (one window), 3..5 skipped; the
// window lands with frame 1 selected; then the probes (worker calls
// counted by op, tests/test_page.py test_page_speed)
const keysNow = '[...document.querySelectorAll("#keys b")].map(b=>b.textContent).join()';
const bigSum = '(()=>{const c=document.getElementById("big"),d=c.getContext("2d").getImageData(0,0,c.width,c.height).data;let s=0;for(let i=0;i<d.length;i+=4)s+=d[i]+d[i+1]+d[i+2];return [c.width,c.height,s]})()';
async function speed(out) {
  await ev("startMs=1e9");
  await previewEnd();
  await ev(COUNT);
  for (const n of [1, 2]) {
    await pick(n);
    await key("Enter");
  }
  await until(decIs(2, "confirmed"), "1 and 2 confirmed");
  for (const n of [3, 4, 5]) {
    await pick(n);
    await key("x");
  }
  await pick(2);
  await pick(1);
  await until(IDLE, "idle");
  // B6: a name being typed survives the frames' writes (no re-pick)
  await ev('document.getElementById("name").value="typing"');
  await ev(OPS0);
  await ev("startMs=300");
  await ev("maybeStart()");
  await until('landed.includes(1) && landed.includes(2) && ' +
              '[...tk.values()].filter(j=>j.kind==="share").every(j=>j.closed)',
              "window landed", 180000);
  await ev(WR_IDLE);
  await until(IDLE, "idle after landing");
  out.land = await ev(OPS);
  out.nameKept = await ev('document.getElementById("name").value');
  await ev('document.getElementById("name").value=""');
  // A2: five quick C+ on landed frame 1, in one go: #keys at once
  await until(IDLE, "idle");
  await ev(OPS0);
  out.clickKeys = await ev('(()=>{for(let i=0;i<5;i++)click(0,1);return ' + keysNow + '})()');
  await until(IDLE, "clicks rendered");
  out.clickOps = await ev(OPS);
  out.clickBig = await ev(bigSum);
  await ev("(async()=>{bigPrint=null;await drawBig()})()");
  out.singleBig = await ev(bigSum);
  // A2: one turn: one rotate, no rotation read
  await ev(OPS0);
  await ev("turn(90)");
  await until(IDLE, "turned");
  out.turnOps = await ev(OPS);
  await ev("turn(-90)");
  await ev("reset()");
  await until(IDLE, "reset");
  // A3: another landed frame: one print call, no name/printGet/rotation
  await pick(1);
  await until(IDLE, "idle");
  await ev(OPS0);
  await pick(2);
  await until(IDLE, "picked 2");
  out.pickOps = await ev(OPS);
  // A4: rows keep their identity across a snapshot; a name shows at once
  out.rowSame = await ev('(async()=>{const r=document.getElementById("jobs").rows[1];' +
    'await onQueue(await api("/api/tasks"));return document.getElementById("jobs").rows[1]===r})()');
  await ev('(()=>{const n=document.getElementById("name");n.value="cat";n.dispatchEvent(new Event("change"))})()');
  await until('document.getElementById("jobs").rows[2].cells[1].textContent==="cat"', "name in the row");
  await ev('(()=>{const n=document.getElementById("name");n.value="";n.dispatchEvent(new Event("change"))})()');
  // B5: five picks, no new rows: #live's size never set, #marks rings
  // the selected frame
  out.liveSets = await ev(`(async()=>{const c=document.getElementById("live");let n=0;
    for(const p of ["width","height"]){const d=Object.getOwnPropertyDescriptor(HTMLCanvasElement.prototype,p);
    Object.defineProperty(c,p,{configurable:true,get(){return d.get.call(this)},set(v){n++;d.set.call(this,v)}})}
    for(const f of [3,4,5,3,4])await pick(f);
    delete c.width;delete c.height;return n})()`);
  out.ringed = await ev("marks.filter(m=>m.on).map(m=>m.n)");
  // B1: 2, 3, back to 2: the second pick of 2 from the cache
  await pick(2);
  await until(IDLE, "2");
  await pick(3);
  await until(IDLE, "3");
  await ev(OPS0);
  await pick(2);
  await until(IDLE, "2 again");
  out.cacheBack = await ev(OPS);
  // a click on 2 prints anew (the +0 print not reused); undone: cached
  await ev(OPS0);
  await ev("click(0,1)");
  await until(IDLE, "clicked");
  out.cacheClick = await ev(OPS);
  await ev(OPS0);
  await ev("click(0,-1)");
  await until(IDLE, "unclicked");
  out.cacheUnclick = await ev(OPS);
  // frame 2 saved with clicks and a turn
  await pick(2);
  await ev("click(1,1);click(1,1);turn(90)");
  await until(IDLE, "frame 2 set");
  const f2 = (k, r) => printIs(2, k, r);
  await until(f2("0 2 0 0", 90), "frame 2 saved");
  // frame 2 as the page holds it, and the saved print after the save
  // timer (300 ms)
  const f2Now = 'kOf(2).join()+"/"+turnOf(2)';
  const settle = () => quiet(500);
  // a click and a turn while the print is read (printSync in flight,
  // as after a load): dropped, the saved ones (scan.json) kept
  await settle();
  await ev("sel===2||pick(2)");
  await until("sel===2&&" + IDLE, "frame 2 selected");
  await ev("printSync();click(0,1);turn(90)");
  await settle();
  out.pickFresh = [await ev(f2Now), await ev(f2("0 2 0 0", 90))];
  // the read fails (printState refused): every frame stays closed to
  // changes, none filled from zero
  await ev('window.__pm=W.postMessage;W.postMessage=(m,t)=>__pm(m.op==="printState"?{...m,op:"refused"}:m,t)');
  await ev("printSync()");
  await until(IDLE, "the print's read refused");
  await ev("click(0,1);turn(90)");
  await settle();
  out.readFail = [await ev("(2 in kk)||(2 in turns)||!!gen.ok"), await ev(f2("0 2 0 0", 90))];
  await ev("W.postMessage=__pm");
  await ev("printSync()");
  await until("gen.ok&&" + IDLE, "the print read");
  await pick(1);
  // a click once pick has sent printGet for a frame the page holds: the
  // click wins over the read
  await ev('pick(2);ft("printText").then(()=>click(0,1))');
  await settle();
  out.pickHeld = await ev(f2Now);
  // resync: a click while printGet is in flight, a turn while rotation
  // is: both win over its answers
  await ev(OPS0);
  await ev('resync(2,new Error("probe"));click(0,1);ft("printText").then(()=>turn(90))');
  await settle();
  out.resync = [await ev(f2Now), await ev(f2("2 2 0 0", 180))];
  out.resyncSeq = await ev('__seq.filter(s=>/^[<>](printGet|rotation|clicks|rotate)$/.test(s))');
  // a turn during resync does not drop its clicks' answer
  await ev('kk[2]=[9,9,9,9];resync(2,new Error("probe"));turn(90)');
  await settle();
  out.split = await ev(f2Now);
  // a read for a strip left behind (review() made new maps) is dropped
  await ev("window.__s=[kk,turns,gen];readPrint(2);gen={k:{},t:{}};kk={};turns={}");
  await until(IDLE, "old read answered");
  out.oldStrip = await ev("(2 in kk)||(2 in turns)");
  await ev("[kk,turns,gen]=__s");
  await ev("reset();turn(90)");
  await settle();
  await pick(1);
  // A1: a quick call goes ahead of a queued heavy one
  await until(IDLE, "idle");
  await ev(OPS0);
  await ev('Promise.all([ft("stripPrint",800),ft("stripPrint",800),ft("previewPrint",3,200)])');
  out.jump = await ev("__seq.filter(x=>x[0]==='<')");
}
// edits: the free-form edits end to end (tests/test_page.py test_page_frames):
// a drawn frame, split and merge with both presets and the buttons, undo and
// redo before anything is scanned, the cap, a frame drawn inside a queued
// window's own task, the half frame's JPEG, the reload (the frames kept,
// the stack gone: tab memory only, plan Q3)
const liveK = () =>
  ev('(()=>{const c=document.getElementById("live"),r=c.getBoundingClientRect();' +
     'return [r.left,r.top,r.width/c.width]})()');
async function dragLive(x0, y0, x1, y1) {
  const [l, t, k] = await liveK();
  await mouse("mousePressed", l + x0 * k, t + y0 * k);
  for (let i = 1; i <= 5; i++)
    await mouse("mouseMoved", l + (x0 + (x1 - x0) * i / 5) * k, t + (y0 + (y1 - y0) * i / 5) * k);
  await mouse("mouseReleased", l + x1 * k, t + y1 * k);
}
// an edit is settled once its putJob has the scan's job (jobPut): reset
// before the action, wait after, so the next undoSnap reads the new text
const editStart = () => ev("jobPut=0");
const editSettled = () => until("jobPut", "edit settled");
async function framesMode(out) {
  await previewEnd();
  await ev("startMs=1e9"); // no countdown while the frames are edited
  out.scanPx = await ev("pxOf(1)");
  const f1 = await ev("frame(1)");
  const f6 = await ev("frame(6)");
  // the empty across margin below the film: the frames stop at 26 mm, the
  // holder is 32 mm across (a preview px is about 0.048 mm at 525 ppi);
  // along, the room is after frame 6 (the holder reaches 231 mm, the last
  // frame ends near 214), where a band overlaps no frame's along span
  const y0 = Math.round(f1.y + f1.h + 8), y1 = y0 + 70;
  const x0 = Math.round(f6.x + f6.w + 12), x1 = x0 + 150;
  // a drag on empty film draws frame 7
  await editStart();
  await dragLive(x0, y0, x1, y1);
  await until('frames.length === 7 && frame(7)', "frame 7 drawn");
  await editSettled();
  out.draw = { n: await ev("frame(7).n"), type: await ev("frame(7).type") };
  // too small a drag is refused, with the engine's message (beside frame 7,
  // on empty film)
  await dragLive(x1 + 30, y0, x1 + 50, y0 + 4);
  await until('/under the minimum/.test(document.getElementById("rst").textContent)', "small refused");
  out.draw.small = await ev('document.getElementById("rst").textContent');
  // split at the cursor (qwerty c): the upper part keeps the number. The
  // cut is chosen on a 3-decimal mm (the job text's precision), so the two
  // touching parts still pass ft_share's order check after a reload/undo
  await pick(7);
  const f7 = await ev("frame(7)");
  const cut7 = await ev('(async()=>{const f=frame(7),b=scan.job.split("[frame 7]\\n")[1].match(/^window = ([^#\\n]*)/m)[1].trim().split(" ").map(Number),m=25.4/525,t=Math.round((b[0]+b[2]/2)*1000)/1000;return f.x+(t-b[0])/m})()');
  await ev("cutAt=" + cut7);
  await editStart();
  await key("c");
  await until('frames.length === 8 && frame(8)', "split by c");
  await editSettled();
  out.split = { n: 8, type: await ev("frame(8).type") };
  // merge 7 with the next in strip order (v): the lower number stays
  await ev("pick(7)");
  await editStart();
  await key("v");
  await until("frames.length === 7", "merged by v");
  await editSettled();
  out.merge = await ev("frames.map(f=>f.n)");
  // dvorak: j splits, k merges (each preset's own keys)
  await ev('localStorage.setItem("keys","dvorak")');
  await ev("pick(7)");
  await ev("cutAt=" + cut7);
  await editStart();
  await key("j");
  await until("frames.length === 8", "split by j");
  await editSettled();
  await editStart();
  await key("k");
  await until("frames.length === 7", "merged by k");
  await editSettled();
  out.dvorak = await ev("frames.map(f=>f.n)");
  await ev('localStorage.setItem("keys","qwerty")');
  // the buttons: Split then Merge on the selected frame
  await pick(7);
  await ev("cutAt=" + cut7);
  await editStart();
  await ev('document.getElementById("sp").click()');
  await until("frames.length === 8", "split by button");
  await editSettled();
  await editStart();
  await ev('document.getElementById("mg").click()');
  await until("frames.length === 7", "merge by button");
  await editSettled();
  out.buttons = await ev("frames.map(f=>f.n)");
  // undo and redo, before anything is scanned: a landed frame refuses (T20)
  await ev('window.undo0=frames.map(f=>[f.n,f.type,f.x]).join("|")');
  // frame 7's peek flipped after the entry undone was taken: the undo
  // keeps the scan's peek (the entry's peek keys re-derived); back
  // after the redo
  await ev('window.pk7=(t)=>(t.split("[frame 7]")[1]||"").split("[frame ")[0].includes("peek = yes")');
  await ev("window.e0=undo.up[undo.up.length-1].text");
  await ev("frameSet(7, ppiOf(7), pk7(e0) ? 0 : 1)");
  await sleep(400);
  await editStart();
  await ev('document.getElementById("un").click()');
  await until('frames.map(f=>[f.n,f.type,f.x]).join("|") !== undo0', "undone");
  await editSettled();
  out.undone = await ev("frames.map(f=>f.n)");
  out.undoPeek = await ev('(async()=>{const b=pk7;' +
    'const sc=await ' + SCAN_NOW + ';' +
    'return [b(e0),b(await peeksNow(e0)),b(sc.job),b(await ft("jobText")),sc.frames.find(f=>f.n===7).peek]})()');
  await editStart();
  await ev('document.getElementById("rd").click()');
  await until('frames.map(f=>[f.n,f.type,f.x]).join("|") === undo0', "redone");
  await editSettled();
  out.redone = await ev("frames.map(f=>f.n)");
  await ev("frameSet(7, ppiOf(7), pk7(e0) ? 1 : 0)");
  // 51 edits: at most 50 stay (the byte cap may cut it further)
  await ev('window.n51=undo.up.length+undo.re.length');
  await ev("window.u0=undo.up[0]");
  await ev('(async()=>{for(let i=0;i<51;i++){const e=await undoSnap("crop",[1]);await undoPush(e)}})()');
  out.cap = await ev("undo.up.length + undo.re.length");
  // the oldest entry went first
  out.capOldGone = await ev("!!u0 && !undo.up.includes(u0)");
  out.capWas = await ev("n51");
  // a frame drawn inside frame 1's QUEUED window gets a task of its own: the
  // queue's window spans the CCD's whole reach across, so a band below the
  // film lies inside it without touching frame 1. Another strip's held sweep
  // keeps the box's queue busy, so frame 1 stays queued long enough to draw
  out.blocker = await ev(BLOCK);
  await until("[...live].includes(" + out.blocker + ")", "blocker in", 20000);
  await ev("startMs=300");
  await pick(1);
  await key("Enter");
  await until('jobOf(1) && jobOf(1).state === "queued"', "1 queued");
  await ev('window.task1=jobOf(1).name');
  const q1 = await ev("jobOf(1).body.frames.slice()");
  await ev("window.ns0=frames.map(f=>f.n).join()");
  const nBefore = await ev("frames.length");
  await dragLive(f1.x + 300, y0, f1.x + 460, y1);
  await until("frames.length === " + (nBefore + 1), "own frame drawn");
  const nn = await ev('frames.map(f=>f.n).find(n=>!ns0.split(",").map(Number).includes(n))');
  // its own peek off (m): it carries frame 1's measured focus
  await pick(nn);
  await key("m");
  await until("fpeek[" + nn + "] === 0", "own frame no peek");
  await key("Enter");
  await until("dec[" + nn + "] === \"confirmed\"", "own frame confirmed");
  // the blocker goes: frame 1's window runs. Without a map it sweeps, and
  // the windows after a sweep wait for its answer (postPlan: sweeping()),
  // so the new frame's own task is posted once frame 1's is answered
  await ev('api("/api/tasks/"+' + out.blocker + ',{method:"DELETE"})');
  await until("jobOf(" + nn + ") && jobOf(" + nn + ").name !== task1", "own task", 120000);
  out.own = {
    one: q1,
    num: nn,
    frames: await ev("jobOf(" + nn + ").body.frames.slice()"),
    name1: await ev("task1"),
    name2: await ev("jobOf(" + nn + ").name"),
  };
  await until('[...tk.values()].every(j=>j.closed)', "own task landed", 120000);
  await ev(WR_IDLE);
  // the half frame (6) scans at the strip's ppi; its JPEG is the share
  // px x its own long side (the planned box's, 24 mm) / 36; 7 stays pending
  await ev("startMs=300");
  await pick(6);
  out.halfBefore = (await badges([6]))[0];
  // no peek (m): it carries frame 1's measured focus
  await key("m");
  await until("fpeek[6] === 0", "6 no peek");
  await key("Enter");
  await until(decIs(6, "confirmed"), "6 confirmed");
  out.halfState = (await badges([6]))[0];
  // only 6 is scanned here: 7 (a band below the film) would put one window
  // over half the strip, and its own JPEG is not the point
  await until("landed.includes(6) && [...tk.values()].every(j=>j.closed)", "landed", 120000);
  out.halfTask = await ev('(()=>{const j=[...tk.values()].find(j=>j.kind==="share"&&j.frames.includes(6));return j&&{frames:j.frames,body:j.body,state:j.state}})()');
  out.halfJob = await ev("scan.job");
  await ev(WR_IDLE);
  // the JPEG written while its window scanned (the same box as its DNG)
  out.halfJpeg = await fileB64("scans/" + out.strip + "/out/06.jpg");
  // the reload keeps the frames (the scan's job); the stack was this
  // tab's memory (plan Q3): gone, Undo off
  await ev("startMs=1e9");
  await until('document.getElementById("un").disabled === false', "undo live");
  await scanNow();
  await reload();
  // load() is through once it picked a frame (sel)
  await until('frames.length && !pvOpen() && jobPut && sel', "reloaded", 90000);
  out.reload = { frames: await ev("frames.map(f=>f.n)"), undo: await ev(stacks),
                 off: await ev('document.getElementById("un").disabled') };
}
// races: edits, undos and redos fired back to back, never waiting for one
// to settle (that wait hid these), each scan.json write held 600 ms; the
// probes look only once everything is quiet
const holdScan = (ms) => 'window.__fail=async n=>{if(/scan\\.json$/.test(n))await new Promise(y=>setTimeout(y,' + ms + '))}';
const SLOW = holdScan(600),
  // held 3 s: a save not flushed would land after review() read the scan
  SLOWU = holdScan(3000),
  FAST = 'window.__fail=async()=>{}';
const framesNow = 'frames.map(f=>[f.n,f.type,f.x]).join("|")';
const stacks = 'undo.up.length+"/"+undo.re.length';
// the scan.json written: [its job is the page's, the undo entries here]
const STATE = '(async()=>{const s=await ' + SCAN_NOW + ';return [!!s&&s.job===scan.job,undo.up.length]})()';
async function races(out) {
  await previewEnd();
  await ev("startMs=1e9");
  const f1 = await ev("frame(1)"), f6 = await ev("frame(6)");
  const y0 = Math.round(f1.y + f1.h + 8), y1 = y0 + 70;
  const x0 = Math.round(f6.x + f6.w + 12);
  out.s0 = await ev(framesNow);
  out.up0 = await ev("undo.up.length");
  await ev(SLOW);
  await ev(APIN);
  // two frames drawn back to back: one snapshot each, and the scan.json
  // written holds the job the second add made
  await dragLive(x0, y0, x0 + 70, y1);
  await dragLive(x0 + 90, y0, x0 + 160, y1);
  await until("frames.length === 8", "two drawn", 30000);
  await quiet();
  out.s2 = await ev(framesNow);
  out.adds = await ev('[undo.up.length,undo.up.length>1&&undo.up[undo.up.length-1].text!==undo.up[undo.up.length-2].text]');
  out.addState = await ev(STATE);
  // a double Ctrl+Z, then a double Ctrl+Shift+Z: two steps each
  await ev('act("undo-edit");act("undo-edit")');
  await quiet();
  out.undo2 = [await ev(framesNow), await ev(stacks)];
  await ev('act("redo-edit");act("redo-edit")');
  await quiet();
  out.redo2 = [await ev(framesNow), await ev(stacks)];
  out.redoState = await ev(STATE);
  await ev(FAST);
  await ev(APIN);
  // an undo whose save is pending when the scan changes: the save goes to
  // the scan it was for (cur moved by hand), none to the other
  await ev('window.__cur=cur');
  await ev('undoEdit(-1).then(()=>{cur="zz-undo"})');
  await quiet();
  out.other = await ev(SCAN_JSON);
  await ev("cur=__cur");
  out.ownState = await ev(STATE);
  out.own = await ev(stacks);
  // an undo, then review() of the scan at once (onSession does that): the
  // pending save is flushed before the scan is read back (its frames the
  // undo's; the stack gone, tab memory only: plan Q3)
  await ev(SLOWU);
  await ev(APIN);
  await ev('window.__fu="";undoEdit(-1).then(()=>{__fu=' + framesNow + ';return review(cur)})');
  // the held save landed (in flight until then), review() done
  await quiet(700, 30000);
  await until("frames.length && !pvOpen() && jobPut && sel", "reviewed", 90000);
  await ev(FAST);
  await ev(APIN);
  out.flush = [await ev(framesNow + "===__fu&&__fu!==''"), await ev(stacks),
               await ev('document.getElementById("rst").textContent')];
}
// edits2: what the edits mode leaves out (tests/test_page.py
// test_page_frames_more): the ops refused while the preview streams; a
// split's new frame's clicks through undo and redo; the selection after a
// merge and an undo; after a reload nothing to undo (plan Q3), then split
// and merge; a queued frame's split refused; an undo over a frame done
// since refused, one over a frame done before allowed
const ctrlKey = (k) => ev('dispatchEvent(new KeyboardEvent("keydown",{key:' + JSON.stringify(k) + ',ctrlKey:true,shiftKey:' + (k === "Z") + '}))');
const errOf = (call) => ev('(async()=>{try{await ' + call + ';return "ok"}catch(e){return e.message}})()');
const rst = () => ev('document.getElementById("rst").textContent');
async function frames2Mode(out) {
  // the preview still streams (its reads paced): every op refused
  await until("pvOpen() && frame(1)", "frame 1 while streaming", 60000);
  out.open = {
    split: await errOf('ft("frameSplit",1,frame(1).x+frame(1).w/2,meta)'),
    merge: await errOf('ft("frameMerge",1,meta)'),
    add: await errOf('ft("frameAdd",[frame(1).x,frame(1).y+frame(1).h+8,150,70],meta)'),
    set: await errOf('ft("framesSet","[strip]\\nholder = 24x217\\n")'),
    still: await ev("!!pvOpen()"),
  };
  release();
  await previewEnd();
  await ev("startMs=1e9");
  // the keys: Ctrl-Z and Ctrl-Shift-Z in both presets
  out.ctrl = await ev('["qwerty","dvorak"].map(p=>[KM.ctrl[p].z,KM.ctrl[p].Z])');
  // split 3 at its middle; C+2 on the new part
  await pick(3);
  await editStart();
  await key("c");
  await until("frames.length === 7", "3 split");
  await editSettled();
  const made = await ev("Math.max(...frames.map(f=>f.n))");
  out.made = made;
  await pick(made);
  await ev("click(0,1);click(0,1)");
  await until("kOf(" + made + ")[0] === 2", "C+2");
  // undo (Ctrl-Z): the new part goes, the selection falls back to a frame
  await editStart();
  await ctrlKey("z");
  await until("frames.length === 6", "split undone");
  await editSettled();
  out.undoSel = await ev("[sel, !!frame(sel)]");
  // redo (Ctrl-Shift-Z, dvorak): the part and its clicks are back
  await ev('localStorage.setItem("keys","dvorak")');
  await editStart();
  await ctrlKey("Z");
  await until("frames.length === 7 && !!frame(" + made + ")", "split redone");
  await editSettled();
  await ev('localStorage.setItem("keys","qwerty")');
  await pick(made);
  await until(keysNow + ' === "+2,0,0,0"', "C+2 shown", 10000).catch(() => {});
  out.redo = {
    k: await ev("kOf(" + made + ")"),
    w: await ev('ft("printGet",' + made + ').then(a=>Array.from(a))'),
    shown: await ev(keysNow),
    file: (await scanNow()).frames.find((f) => f.n === made),
  };
  // merge the new part (selected) with the next (4): 4 is kept, and the
  // selection follows it
  await editStart();
  await key("v");
  await until("frames.length === 6 && !frame(" + made + ")", "merged");
  await editSettled();
  out.mergeSel = await ev("sel");
  // a click with the selection on a gone frame sends nothing
  out.guard = await ev('(()=>{const s=sel;sel=' + made + ';click(0,1);reset();turn(90);const k=kk[' + made + '];sel=s;return k})()');
  // the reload (once the scan has the merge's job): the stack was this
  // tab's memory (plan Q3), Ctrl-Z has nothing to undo; the merge stays,
  // and the merged part's entry went with it (no file of its own)
  out.merged = await scanNow();
  await reload();
  // load() is through once it picked a frame (sel)
  await until('frames.length && !pvOpen() && jobPut && sel', "reloaded", 90000);
  await ev("startMs=1e9");
  await ctrlKey("z");
  await until('/nothing to undo/.test(document.getElementById("rst").textContent)', "nothing to undo", 10000).catch(() => {});
  out.reloadUndo = { n: await ev("frames.map(f=>f.n)"), said: await rst(), stacks: await ev(stacks) };
  // split and merge after the reload: 5 split (a new number), merged back
  const n0 = await ev("frames.length");
  await pick(5);
  await editStart();
  await key("c");
  await until("frames.length === " + (n0 + 1), "5 split after reload");
  await editSettled();
  const made5 = await ev("Math.max(...frames.map(f=>f.n))");
  await editStart();
  await key("v");
  await until("frames.length === " + n0, "5 merged after reload");
  await editSettled();
  out.reloadEdits = { made: made5, n: await ev("frames.map(f=>f.n)") };
  // frame 1 queued (another strip's sweep holds the box): its split refused
  out.blocker = await ev(BLOCK);
  await until("[...live].includes(" + out.blocker + ")", "blocker in", 20000);
  for (const n of await ev("frames.map(f=>f.n).filter(n=>n!==1)")) {
    await pick(n);
    await key("x");
  }
  await ev("startMs=300");
  await pick(1);
  await key("Enter");
  await until('jobOf(1) && jobOf(1).state === "queued"', "1 queued");
  await key("c");
  await until('/is in the job|queued/.test(document.getElementById("rst").textContent)', "queued split refused", 10000).catch(() => {});
  out.queuedSplit = [await rst(), await ev("frames.length")];
  await ev('api("/api/tasks/"+' + out.blocker + ',{method:"DELETE"})');
  await until("landed.includes(1) && [...tk.values()].every(j=>j.closed)", "1 landed", 120000);
  await ev(WR_IDLE);
  await ev("startMs=1e9");
  // an entry over frame 1 from before it landed (its started set empty):
  // the undo is refused
  await ev('(async()=>{const t=scan.job;const e=await undoSnap("crop",[1]);e.text=t.replace(/(\\[frame 1\\][^]*?window = )([\\d.]+)/,(m,a,b)=>a+(+b+0.5).toFixed(3));undo.up.push(e);e.started=[]})()');
  await editStart();
  await ctrlKey("z");
  await until('/frame 1 is done since: undo would change it/.test(document.getElementById("rst").textContent)', "undo over 1 refused", 10000).catch(() => {});
  out.doneRefused = await rst();
  // the same entry pushed after 1 landed (1 in its started set): allowed,
  // 1 is a rescan
  await ev("undo.up[undo.up.length-1].started=[1]");
  await ev('document.getElementById("rst").textContent=""');
  await editStart();
  await ctrlKey("z");
  await until("rescan.has(1)", "undo over 1 allowed", 20000).catch(() => {});
  out.doneAllowed = [await rst(), await ev("rescan.has(1)")];
}
const share1 = '[...tk.values()].find(j=>j.kind==="share")';
async function mapCheck(out, near = 0) {
  await ev("startMs=1e9");
  await previewEnd();
  // the seed: frame 1's window as the page plans it, its holder +
  // bucket's history: one search at cell, its in-focus score 0.17 (the
  // proxy's stripes of amplitude 400: 2 x 400 / 4700); the peek switch on
  out.seed = await ev('(async()=>{await planFor([1]);await ft("focusmapUse",fmHolder);' +
    'const t=(await ft("tasks",cur))[0];' +
    'await api("/api/focusmap",{method:"PUT",body:fmHolder+" "+(t.bucket+' + near + ')+" peaks 0/20261101/3/0/0/170000\\n"});' +
    'ls("peek","1");document.getElementById("peek").checked=true;' +
    'fm.ok=0;await mapBoot();return {bucket:t.bucket,step:t.step}})()');
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent+" |band "+(fzAt&&fzAt[2]))).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})');
  await ev("window.plotted=0;{const p0=plot;plot=()=>{plotted=!document.getElementById(\"fz\").hidden||1;p0()}}");
  await onlyFrame1();
  // a boolean: the task by value would carry its data (j.td's crops)
  await until("!!" + share1, "search posted", 30000);
  out.body = await ev(share1 + ".body");
  await until('landed.includes(1) && [...tk.values()].filter(j=>j.kind==="share").every(j=>j.closed)',
              "window ended", 120000);
  await ev(WR_IDLE);
  out.more = await ev(share1 + ".more");
  out.found = await ev(share1 + ".found");
  out.scan = await ev(share1 + ".scan");
  // the map's line comes after the window (rule 7's check first)
  // the window's own result: a peaks entry not the seed's (dated
  // 20261101)
  await until('get("/api/focusmap").then(t=>/ peaks .*\\/(?!20261101)\\d{8}\\//.test(t))', "peaks stored", 30000);
  out.scanEnd = await scanNow();
  out.map = await ev('get("/api/focusmap")');
  out.fmw = await ev('document.getElementById("fmw").textContent');
  out.seen = await ev("stSeen");
  out.plot = await ev("!!plotted");
}
// mapok, then a reload: frame 1 planned again (its peek on) searches
// with its own band's reference, one crop (out.again)
async function mapok(out) {
  await mapCheck(out);
  await reload();
  await until('typeof frames === "object" && frames.length >= 1 && !pvOpen() && fm.ok', "reloaded", 60000);
  out.again = await ev('(async()=>{await ft("focusmapUse",fmHolder);await planFor([1]);' +
    'return (await ft("tasks",cur)).map(t=>[t.source,t.n,t.reference>0,t.frame])})()');
}
const mapsearch = (out) => mapCheck(out);
// the offset stored 50 above the window's bucket only (its nearest): the
// search from it
const mapnear = (out) => mapCheck(out, 50);
// nothing in the map, the peek switch off: frame 1's window at the
// built-in curve (0), no crops
async function peekoff(out) {
  await ev("startMs=1e9");
  await previewEnd();
  await onlyFrame1();
  await until("!!" + share1, "window posted", 30000);
  out.body = await ev(share1 + ".body");
  await until('landed.includes(1) && [...tk.values()].filter(j=>j.kind==="share").every(j=>j.closed)',
              "window ended", 120000);
  out.map = await ev('get("/api/focusmap")');
  out.scanEnd = await scanNow();
}
async function edge(out) {
  await ev("startMs=1e9");
  await previewEnd();
  await onlyFrame1();
  await until('/focus calibration required/.test(document.getElementById("fmw").textContent)',
              "calibration warning", 120000);
  out.fmw = await ev('document.getElementById("fmw").textContent');
  out.body = await ev(share1 + ".body");
  await until('[...tk.values()].filter(j=>j.kind==="share").every(j=>j.closed)', "window ended", 60000);
  out.map = await ev('get("/api/focusmap")');
  out.state1 = await ev(fresh("stateOf(frame(1))"));
}

// the page's look at w x h: a screenshot (name.png in the screenshot dir)
// and its measures
const LOOK = `(()=>{const q=s=>document.querySelector(s),bg=e=>e&&getComputedStyle(e).backgroundColor,
  hs=[...document.querySelectorAll("button")].filter(b=>b.offsetParent).map(b=>b.getBoundingClientRect().height);
  return {sw:document.documentElement.scrollWidth,iw:innerWidth,nav:q("nav").getBoundingClientRect().height,
  btn:Math.min(...hs),body:bg(document.body),bw:bg(q("#bw")),fst:bg(q("#fst")),
  state:q("#fst")&&q("#fst").textContent,sc:typeof SC==="object"?SC:null,
  pb:q("#pb")&&getComputedStyle(q("#pb")).animationName,
  kbd:[...document.querySelectorAll("#keys kbd,.acts kbd")].map(k=>k.textContent).join()}})()`;
async function look1(name, width, height) {
  await cdp("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 1, mobile: false }, R().sid);
  await ev("new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)))");
  const { data } = await cdp("Page.captureScreenshot", { format: "png" }, R().sid);
  writeFileSync(join(R().dl, name + ".png"), Buffer.from(data, "base64"));
  return ev(LOOK);
}
async function lookAt(out, name) {
  out[name] = { wide: await look1(name + "-1280", 1280, 800),
                phone: await look1(name + "-390", 390, 844) };
  await cdp("Emulation.clearDeviceMetricsOverride", {}, R().sid);
}
async function look(out) {
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('document.querySelectorAll("#res .res").length === 8', "landing");
  await lookAt(out, "landing");
  await scan(out);
  await previewEnd();
  await lookAt(out, "review");
  await cdp("Emulation.setEmulatedMedia", { features: [{ name: "prefers-reduced-motion", value: "reduce" }] }, R().sid);
  out.reduced = await ev('getComputedStyle(document.getElementById("pb")).animationName');
}

// card C's library: frame 1's files (scans/<id>/raw/01.dng, out/01.jpg,
// out/thumbs/01.jpg) written while its window scans (there before its
// data ended, in several writes), through a small spool, and the scan's
// scan.json and raw/strip.dng; then no folder API: SCAN off, said. No
// downloads anywhere.
const QSW = 'document.getElementById("qsw").textContent';
async function folder(out) {
  await previewEnd();
  // the spool's cap small (stream.js: its acks held at it until the
  // writer drains); each backlog the worker said, and #qsw's words
  await ev('SD.spoolCap=64<<10;window.__spool=[];window.__qsw=[];SD.onspool=td=>{__spool.push([td.spool.b,td.spool.full]);wrShow()};' +
    'new MutationObserver(()=>__qsw.push(document.getElementById("qsw").textContent)).observe(document.getElementById("qsw"),{childList:true,characterData:true,subtree:true})');
  await onlyFrame1();
  // the frame's files: there before the window's data ended (its last
  // line and END held by the gate), each in more than one write
  await until('/^wrote /.test(' + QSW + ')', "live written", 60000);
  release();
  await until('landed.includes(1) && [...tk.values()].every(j=>j.closed)', "landed", 120000);
  await ev(WR_IDLE);
  out.scan = await scanNow();
  out.live = { said: await ev(QSW), files: await ev(LIB_LS()),
               calls: await ev("window.__calls"), closed: await ev("window.__closed"),
               aborts: await ev("window.__aborts") };
  const at = "scans/" + out.strip + "/";
  out.liveJpeg = await fileB64(at + "out/01.jpg");
  out.liveThumb = await fileB64(at + "out/thumbs/01.jpg");
  out.liveDng = await fileB64(at + "raw/01.dng");
  out.proxy = await fileB64(at + "raw/strip.dng");
  // the window as the page planned and answered it (scan.json's focus
  // and raw records are checked against it)
  out.task = await ev('(()=>{const j=[...tk.values()].find(j=>j.kind==="share");return {id:j.id,' +
    'boot:lastQ.boot||0,offset:fzAt&&fzAt[0],sweep:offsetsOf(j),ppi:j.body.window.ppi,bin:j.body.window.bin}})()');
  out.versions = { libft: await ev('ft("version")'), sancho: await ev('api("/api/status").then(j=>j.version)') };
  // the window's lines never kept here; its spool gone once its frame
  // closed (the preview's stays)
  const win = await ev('[...tk.values()].find(j=>j.kind==="share").name');
  await until(opfsLs(out.strip) + '.then(r=>!r.some(f=>f.name.startsWith(' + JSON.stringify(win + "@") + ')))', "spool removed", 30000).catch(() => {});
  out.spool = { keep: await ev('[...tk.values()].filter(j=>j.kind==="share").map(j=>j.td && j.td.o.keep)'),
                said: await ev("__spool"), qsw: await ev("__qsw"), win,
                opfs: (await ev(opfsLs(out.strip))).map(f => f.name) };
  // Firefox / iOS: no folder API -> SCAN off, said in card C
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden', "landing", 30000);
  await ev('(()=>{Object.defineProperty(window,"showDirectoryPicker",{value:undefined,writable:true,configurable:true})})()');
  await ev("outSession()");
  await until('document.getElementById("scan").disabled && /no folder write API/.test(document.getElementById("oq-say").textContent)', "no api said", 10000);
  out.noapi = { said: await ev('document.getElementById("oq-say").textContent'),
                disabled: await ev('document.getElementById("scan").disabled') };
}

// card C, the library's rows (no scan): none chosen, a cancel, an empty
// folder (Create library here), a re-pick, a folder gone, a newer and a
// broken library.json (read only, never rewritten), the library again
// (IndexedDB: its handle alone); a new tab: the remembered library, its
// permission asked again (refused, then allowed); no folder API
const SAY = 'document.getElementById("oq-say").textContent',
  PATH = 'document.getElementById("oq-path").textContent';
const CARD = `({path:${PATH},say:${SAY},err:document.getElementById("oq-say").classList.contains("err"),
  off:document.getElementById("scan").disabled,choose:!document.getElementById("oq-choose").hidden,
  create:!document.getElementById("oq-create").hidden,allow:!document.getElementById("oq-allow").hidden})`;
// an OPFS folder (name) with one file in it (text), made from the page
const MKLIB = (name, file, text) => `(async()=>{const d=await (await navigator.storage.getDirectory())
  .getDirectoryHandle(${JSON.stringify(name)},{create:true});const w=await (await d.getFileHandle(
  ${JSON.stringify(file)},{create:true})).createWritable();await w.write(${JSON.stringify(text)});await w.close()})()`;
async function outrows(out) {
  await fsa("granted", "granted", "", R().sid, false);
  await bare();
  out.none = await ev(CARD);
  // a cancelled pick changes nothing (nothing remembered)
  await ev('void Object.defineProperty(window,"showDirectoryPicker",{value:async()=>{throw new DOMException("x","AbortError")},writable:true,configurable:true})');
  await ev('document.getElementById("oq-choose").click()');
  await until('/cancelled/.test(' + SAY + ')', "cancel", 10000);
  out.cancel = Object.assign(await ev(CARD), { kept: await ev("libGet().then(h=>!!h)") });
  // an empty folder: not a library yet, made one by the click
  await fsa("granted", "granted", "");
  await ev('document.getElementById("oq-choose").click()');
  await until('!document.getElementById("oq-create").hidden', "not a library", 10000);
  out.empty = Object.assign(await ev(CARD), { picked: await ev("window.__picked"),
                                              files: await ev(LIB_LS()) });
  await ev('document.getElementById("oq-create").click()');
  await until("outReady()", "created", 10000);
  out.made = Object.assign(await ev(CARD), { files: await ev(LIB_LS()), calls: await ev("window.__calls"),
    scans: await ev('navigator.storage.getDirectory().then(r=>r.getDirectoryHandle("lib")).then(d=>d.getDirectoryHandle("scans")).then(()=>true,()=>false)') });
  // a re-pick wins: another empty folder; then gone outside the page
  await ev('window.__pick="lib2"');
  await ev('document.getElementById("oq-choose").click()');
  await until(PATH + '==="lib2"&&/not a library yet/.test(' + SAY + ')', "repick", 10000);
  out.repick = Object.assign(await ev(CARD), { picked: await ev("window.__picked") });
  await ev('navigator.storage.getDirectory().then(r=>r.removeEntry("lib2",{recursive:true}))');
  await ev("outSession()");
  await until('/gone/.test(' + SAY + ')', "gone", 10000);
  out.gone = await ev(CARD);
  // a newer library and a broken library.json: said, left as they are
  const newer = '{"format": "flextight-library", "schema": 2, "more": 1}\n', broken = '{"format": "flext';
  await ev(MKLIB("lib3", "library.json", newer));
  await ev(MKLIB("lib4", "library.json", broken));
  await ev('window.__calls={};window.__pick="lib3"');
  await ev('document.getElementById("oq-choose").click()');
  await until(PATH + '==="lib3"&&/newer/.test(' + SAY + ')', "newer", 10000);
  out.newer = Object.assign(await ev(CARD), { files: await ev(LIB_LS("lib3")) });
  await ev('window.__pick="lib4"');
  await ev('document.getElementById("oq-choose").click()');
  await until(PATH + '==="lib4"&&/library.json/.test(' + SAY + ')', "broken", 10000);
  out.broken = Object.assign(await ev(CARD), { files: await ev(LIB_LS("lib4")), calls: await ev("window.__calls") });
  out.newerText = newer;
  out.brokenText = broken;
  // the library again; IndexedDB holds its handle and nothing else
  await ev('window.__pick="lib"');
  await ev('document.getElementById("oq-choose").click()');
  await until("outReady()", "the library again", 10000);
  out.back = Object.assign(await ev(CARD), {
    db: await ev(`libDB().then(db=>new Promise(y=>{const q=db.transaction("folders").objectStore("folders").getAllKeys();q.onsuccess=()=>y(q.result)}))`),
    same: await ev('Promise.all([libGet(),navigator.storage.getDirectory().then(r=>r.getDirectoryHandle("lib"))]).then(([a,b])=>a.isSameEntry(b))') });
  // a new tab (its own session, a viewer): the remembered library, its
  // permission asked again (Chrome: once after a restart): refused, allowed
  const t2 = await tab();
  await fsa("prompt", "denied", "", t2, false);
  await cdp("Page.navigate", { url: R().url }, t2);
  await until('/Allow access/.test(' + SAY + ')', "new tab asks", 30000, t2);
  await until('typeof ctl === "function" && !ctl()', "new tab viewer", 10000, t2);
  out.tab = await ev(CARD, t2);
  await ev('document.getElementById("oq-allow").click()', t2);
  await until('/refused/.test(' + SAY + ')', "refused", 10000, t2);
  out.refused = await ev(CARD, t2);
  await fsa("prompt", "granted", "", t2);
  await ev('document.getElementById("oq-allow").click()', t2);
  await until("outReady()", "allowed", 10000, t2);
  out.allowed = Object.assign(await ev(CARD, t2), { requested: await ev("window.__requested", t2) });
  // iOS / Firefox: no folder API, no share sheet: no library, said; SCAN off
  await ev('(()=>{Object.defineProperty(window,"showDirectoryPicker",{value:undefined,writable:true,configurable:true})})()');
  await ev("outSession()");
  await until('/no folder write API/.test(' + SAY + ')', "no folder API said", 10000);
  out.noDir = Object.assign(await ev(CARD),
                            { sheet: await ev('typeof canShareFiles + "/" + typeof sheetCache') });
}

// qsswitch: frame 1's dngBegin held; another strip opened while
// it waits; then released: nothing left in the folder; back on the
// strip, frame 1 opens on the engine again (its slot was let go)
async function qsswitch(out) {
  await previewEnd();
  await ev(`(()=>{const pm=W.postMessage.bind(W);window.__jb=null;window.__held=0;
    W.postMessage=(m,t)=>{if(m&&m.op==="dngBegin"&&!window.__jb){window.__jb=m.a;window.__held=1;
    window.__go=()=>pm(m,t);return}return pm(m,t)}})()`);
  await onlyFrame1();
  await until("window.__held", "dngBegin held", 120000);
  const s = out.strip;
  await ev('location.hash="#s=zz_other"');
  await until('cur === "zz_other" && wrOn.size === 0', "other strip", 30000);
  release();
  await ev("window.__go()");
  await sleep(1500);
  out.away = { files: await ev(LIB_LS()), aborts: await ev("window.__aborts"),
               said: await ev('(document.getElementById("qsw")||{}).textContent||""') };
  await ev('location.hash="#s=' + s + '"');
  await until('cur === ' + JSON.stringify(s) + ' && pvOk && !sv.live', "back", 90000);
  out.probe = await ev(`(async()=>{try{const r=await ft("dngBegin",...window.__jb);
    await ft("dngAbort",r.handle);return "ok"}catch(e){return String(e.message||e)}})()`);
  out.files = await ev(LIB_LS());
}

// livestop: frame 1's window held a quarter in (the gate), Stop while its
// files are being written: the folder's writables aborted, no file left
async function livestop(out) {
  await previewEnd();
  await onlyFrame1();
  const base = "scans/" + out.strip + "/";
  await until('/writing \\S+ [1-9]\\d* %/.test(document.getElementById("qsw").textContent)', "live writing", 120000);
  out.mid = { said: await ev('document.getElementById("qsw").textContent'),
              files: await ev(LIB_LS()), calls: await ev("window.__calls") };
  await ev('document.getElementById("stop").click()');
  release();
  await until('/nothing kept/.test(document.getElementById("qsw").textContent)', "live aborted", 60000);
  await until('[...tk.values()].every(j=>j.closed)', "stopped", 60000);
  out.scan = await scanNow();
  out.stopped = { said: await ev('document.getElementById("qsw").textContent'),
                  files: await ev(LIB_LS()), aborts: await ev("window.__aborts"),
                  tasks: await ev(tasksNow), base };
}

// the spool (spec S2, rule 8): every write into the folder takes 300 ms
// (a slow NAS mount). Window {1} under the spool's cap: the backlog
// grows, the acks go on, the scanner never waits on the folder; window
// {6} with the cap small (64 KB): the acks held at it, the scanner waits
// as the writer drains (S6: said). The JPEG box off: the DNGs alone
const SPOOLS = 'window.__spool=[];SD.onspool=td=>{__spool.push([td.spool.b,td.spool.full]);wrShow()}';
async function slowfolder(out) {
  await fsa("granted", "granted", "await new Promise(y=>setTimeout(y,300))");
  await ev(SPOOLS);
  await previewEnd();
  await onlyFrame1();
  await until('landed.includes(1) && [...tk.values()].every(j=>j.closed)', "frame 1 written", 240000);
  await ev(WR_IDLE);
  out.spool1 = await ev("__spool.splice(0)");
  await ev("SD.spoolCap=64<<10");
  await pick(6);
  await key("Enter");
  await until('landed.includes(6) && [...tk.values()].filter(j=>j.kind==="share").length === 2 && [...tk.values()].every(j=>j.closed)', "frame 6 written", 240000);
  await ev(WR_IDLE);
  out.spool6 = await ev("__spool.splice(0)");
  await scanNow();
  out.sizes = await ev(LIB_LS() + ".then(r=>Object.fromEntries(Object.entries(r).map(([n,f])=>[n,f.size])))");
  out.files = Object.keys(out.sizes);
}
// rule 9: frame 1's window cut short by the box (ftwebd_fake's
// FTWEBD_FAKE_SHORT_SCAN): its files aborted (none left), failed in the
// scan, not written; its spool removed (S4)
async function short(out) {
  await previewEnd();
  await onlyFrame1();
  const shares = '[...tk.values()].filter(j=>j.kind==="share")';
  await until(shares + '.length && ' + shares + '.every(j=>j.closed)', "window ended", 180000);
  await ev(WR_IDLE);
  out.win = await ev(shares + '[0].name');
  out.state = await ev(shares + '[0].srv');
  await until(opfsLs(out.strip) + '.then(r=>!r.some(f=>f.name.startsWith(' + JSON.stringify(out.win + "@") + ')))', "spool removed", 10000).catch(() => {});
  out.opfs = (await ev(opfsLs(out.strip))).map(f => f.name);
  out.scan = await scanNow();
  out.files = await ev(LIB_LS());
  out.said = await ev(QSW);
  out.landed = await ev("landed.slice()");
}
// recovery (rule 6): frame 1 written; the page reloaded while window
// {6} scans (the gate holds it a quarter in): it goes on from the
// window's spool (the same task, pulled on from its count; no stop, no
// rescan), frame 1 not written again (U12); nothing written until the
// folder's permission, forgotten by the reload, is allowed (U21, #alw).
// Then the preview's spool
// gone and frame 3 confirmed, not yet queued: a reload scans the preview
// again for the screen (the frames as they were, each its own balance
// from it) and queues frame 3 alone (U11, U13). Frame 4
// confirmed, its DNG failed last in the scan: on retry, not queued;
// frame 5 written (its record): done
const writing = (n) => '/writing \\S+\\/' + String(n).padStart(2, "0") + '\\.dng [1-9]\\d* %/.test(' + QSW + ')';
async function recover(out) {
  await previewEnd();
  await onlyFrame1();
  await until(writing(1), "frame 1 writing", 120000);
  release();
  await until('landed.includes(1) && [...tk.values()].every(j=>j.closed)', "frame 1 written", 120000);
  arm();
  await pick(6);
  await key("Enter");
  await until(writing(6), "frame 6 writing", 120000);
  out.before = { tasks: await ev(tasksNow), job: await ev("scan.job") };
  // U21: the folder's permission forgotten by the reload: nothing written
  // until "Allow the folder and go on" is clicked, then the writes go on
  await reload(R().sid, "prompt");
  release();
  await until('!document.getElementById("alw").hidden', "the folder asked", 30000);
  await sleep(1500);
  // (the library's files are OPFS's: frame 1's and the reload's
  // leftovers of frame 6 stay; __calls: the writes since the reload)
  out.asked = await ev("[window.__writes, Object.keys(window.__calls).length, window.__requested]");
  out.askedFiles = await ev(LIB_NAMES);
  await ev('document.getElementById("alw").click()');
  await until('typeof landed === "object" && landed.includes(6) && [...tk.values()].some(j=>j.kind==="share") && [...tk.values()].every(j=>j.closed)', "frame 6 written after the reload", 120000);
  await ev(WR_IDLE);
  await scanNow();
  out.after = { tasks: await ev(tasksNow), files: await ev(LIB_NAMES),
                calls: await ev("Object.keys(window.__calls).sort()"),
                landed: await ev("landed.slice()"), requested: await ev("window.__requested"),
                alw: await ev('document.getElementById("alw").hidden') };
  // the preview's spool gone (as on another browser); frame 3 confirmed,
  // its countdown held
  await ev("startMs=1e9");
  await pick(3);
  await key("Enter");
  await until(decIs(3, "confirmed"), "frame 3 confirmed");
  for (const n of [4, 5]) {
    await pick(n);
    await key("Enter");
    await until(decIs(n, "confirmed"), "frame " + n + " confirmed");
  }
  // frame 4: written, then its rescan's DNG failed; frame 5: a DNG
  // written (its records only: the files are not the point)
  const raw = (n) => '{op:"raw",n:' + n + ',base:"0' + n + '",bytes:1,sha256:"0".repeat(64),task:999,boot:0}';
  await ev('(async()=>{scanChange(' + raw(4) + ');scanChange({op:"failed",n:4,why:"test"});' +
           'await scanChange(' + raw(5) + ');scanSave()})()');
  await scanNow();
  await ev('SD.remove(cur,"strip")');
  await until(opfsLs(out.strip) + '.then(r=>!r.some(f=>f.name.startsWith("strip@")))', "preview spool removed", 10000);
  await reload();
  await until('typeof sv === "object" && !!sv.keep', "preview for the screen", 30000);
  await until('landed.includes(3) && [...tk.values()].some(j=>j.kind==="share") && [...tk.values()].every(j=>j.closed)', "frame 3 written", 180000);
  await ev(WR_IDLE);
  await scanNow();
  out.again = { files: await ev(LIB_NAMES), calls: await ev("Object.keys(window.__calls).sort()"),
                landed: await ev("landed.slice()"),
                job: await ev("scan.job"), tasks: await ev(tasksNow),
                previews: await ev('api("/api/tasks").then(q=>q.tasks.filter(x=>x.kind==="preview").map(x=>[x.id,x.state]))'),
                nf: await ev("frames.length"),
                st45: await ev(fresh("[4,5].map(n=>stateOf(frames.find(f=>f.n===n)))")),
                q45: await ev("[4,5].map(n=>!!jobOf(n))"),
                // frame 1's JPEG and frame 3's (after the screen-only
                // preview: its balance from that preview's crop)
                jpg1: await fileB64("scans/" + out.strip + "/out/01.jpg"),
                jpg3: await fileB64("scans/" + out.strip + "/out/03.jpg") };
}

// a function run in the page (its source sent, so page globals inside),
// its arguments as JSON
const inPage = (fn, ...args) => ev("(" + fn.toString() + ")(..." + JSON.stringify(args) + ")");
// scan.json v4 as the plan's table has it (plan 2026-11-26 section 2,
// + the focus search, + dust removal, + a JPEG's noise reduction): a
// frame, its raw and out records, a scan
const NN2 = (n) => String(n).padStart(2, "0");
const V4_FRAME = (n, o = {}) => Object.assign({
  n, decision: "confirmed", ppi: null, peek: null, name: "", emulsion: null, cmyd: [0, 0, 0, 0],
  rotate: 0, dust: false, detail: { nr_sensor: 0, nr_chroma: 0, nr_grain: 0, sharpen: 0 }, focus: null,
  raw: null, failed: null, out: null }, o);
const V4_RAW = (n, bytes) => ({ file: "raw/" + NN2(n) + ".dng", bytes, sha256: "ab".repeat(32),
                                task: 7, boot: 1 });
const V4_OUT = (n) => ({ file: "out/" + NN2(n) + ".jpg", thumb: "out/thumbs/" + NN2(n) + ".jpg",
                         libft: "1.0.0-alpha1", stock: "portra400", look: "", cmyd: [0, 0, 0, 0],
                         rotate: 0, dust: false,
                         detail: { nr_sensor: 1, nr_chroma: 2, nr_grain: 0, sharpen: 0 } });
const V4_SCAN = (frames, o = {}) => Object.assign({
  schema: 4, created: "2026-11-26T10:00:00",
  versions: { libft: "1.0.0-alpha1", sancho: "1.0.0-alpha1" },
  holder: { choice: "auto", type: "24x217", code: "0A1F", note: "" }, ppi: 1730, jpeg: true,
  stock: "portra400", look: "", proxy: null, detected: null, job: null, focus: null,
  frames }, o);
// the page's own: OPFS folders by path (made), files put (text, or a
// count of zero bytes) and removed, every file's text by path; __calls
// cleared after (the checks: nothing written)
const KIT = `(()=>{const root=()=>navigator.storage.getDirectory();
  const dirAt=async p=>{let d=await root();for(const x of p.split("/").filter(Boolean))d=await d.getDirectoryHandle(x,{create:true});return d};
  const put=async(p,v)=>{const i=p.lastIndexOf("/"),d=await dirAt(p.slice(0,i)),
    w=await (await d.getFileHandle(p.slice(i+1),{create:true})).createWritable();
    await w.write(typeof v==="number"?new Uint8Array(v):v);await w.close()};
  const rm=async p=>{const i=p.lastIndexOf("/");await (await dirAt(p.slice(0,i))).removeEntry(p.slice(i+1),{recursive:true})};
  const texts=async(p,at="",r={})=>{for await(const [n,h] of (await dirAt(p)).entries())
    if(h.kind==="directory")await texts(p+"/"+n,at+n+"/",r);else r[at+n]=await (await h.getFile()).text();return r};
  const dirs=async(p,at="",r=[])=>{for await(const [n,h] of (await dirAt(p)).entries())
    if(h.kind==="directory"){r.push(at+n+"/");await dirs(p+"/"+n,at+n+"/",r)}return r.sort()};
  window.__kit={root,dirAt,put,rm,texts,dirs}})()`;
// library.js on libraries built in OPFS (one per row of the spec's
// altered-folders table but "SHA-256 before re-render", phase C): what
// libOpen and libScans say, and that neither wrote a byte (__calls, every
// file's text before and after); then card C's pick into IndexedDB (the
// old key "share" dropped), libCreate, scanName, scanCheck and scanWrite
// (one chain per scan, never over a broken or newer scan.json)
async function library(out) {
  await fsa("granted", "granted", "", R().sid, false);
  await bare();
  await ev(KIT);
  const s1 = V4_SCAN([
    V4_FRAME(1, { raw: V4_RAW(1, 10), out: V4_OUT(1) }),
    V4_FRAME(2, { raw: V4_RAW(2, 10) }),
    V4_FRAME(3, { raw: V4_RAW(3, 10) }),
    V4_FRAME(4, { raw: V4_RAW(4, 10), out: V4_OUT(4) }),
    V4_FRAME(5, { raw: V4_RAW(5, 10), out: V4_OUT(5) }),
    V4_FRAME(6, { raw: V4_RAW(6, 10), out: V4_OUT(6) }),
    V4_FRAME(7, { decision: "pending" }),
  ], { proxy: "raw/strip.dng" });
  const one = V4_SCAN([V4_FRAME(1, { raw: V4_RAW(1, 4) })]);
  const lib1 = '{"format": "flextight-library", "schema": 1}\n';
  // the table's library, t/
  await inPage(async (s1, one, lib1) => {
    const P = __kit.put, J = (o) => JSON.stringify(o, null, 2);
    await P("t/library.json", lib1);
    // non-scan entries in the library's root, Chrome's leftovers
    await P("t/notes.txt", "mine");
    await P("t/Photos/a.jpg", 7);
    await P("t/.DS_Store", 3);
    await P("t/library.json.crswap", 2);
    await P("t/scans/stray.txt", "not a scan");
    // 001: a frame each per row (raw ok/missing/size changed, out cache)
    const a = "t/scans/2026-11-26_001/";
    await P(a + "scan.json", J(s1));
    await P(a + "raw/strip.dng", 20);
    for (const n of [1, 4, 5, 6]) await P(a + "raw/0" + n + ".dng", 10);
    await P(a + "raw/03.dng", 12);
    await P(a + "out/01.jpg", 5);
    await P(a + "out/thumbs/01.jpg", 3);
    await P(a + "out/thumbs/04.jpg", 3);
    await P(a + "out/05.jpg", 5);
    await P(a + "out/06.jpg", "edited by hand");
    await P(a + "out/thumbs/06.jpg", 3);
    // unknown files: listed, never adopted; a staged write ignored
    await P(a + "raw/extra.dng", 10);
    await P(a + "out/stray.jpg", 5);
    await P(a + "out/thumbs/stray.jpg", 3);
    await P(a + "notes.txt", "about this scan");
    await P(a + "old/x.dng", 10);
    await P(a + "raw/01.dng.crswap", 4);
    // a scan folder renamed by hand
    await P("t/scans/renamed by hand/scan.json", J(one));
    await P("t/scans/renamed by hand/raw/01.dng", 4);
    // one removed: gone, nothing to clean
    await P("t/scans/2026-11-26_005/scan.json", J(one));
    await __kit.rm("t/scans/2026-11-26_005");
    // scan.json missing, unparseable, not v3 (a key unknown, a type
    // wrong), newer (read only), below v1 (no such schema)
    await P("t/scans/2026-11-25_010/raw/01.dng", 4);
    await P("t/scans/2026-11-26_002/scan.json", "{not json");
    await P("t/scans/2026-11-26_003/scan.json", J(Object.assign({}, one, { rating: 5 })));
    await P("t/scans/2026-11-26_004/scan.json", J(Object.assign({}, one, { ppi: "high" })));
    await P("t/scans/2026-11-26_006/scan.json", J({ schema: 5, anything: [1] }));
    await P("t/scans/2026-11-26_008/scan.json", J(Object.assign({}, one, { schema: 0 })));
    window.__calls = {};
  }, s1, one, lib1);
  out.before = await inPage(() => __kit.texts("t"));
  out.open = await inPage(async () => libOpen(await __kit.dirAt("t")));
  out.scans = await inPage(async () => libScans(await __kit.dirAt("t")));
  out.after = await inPage(() => __kit.texts("t"));
  out.calls = await ev("window.__calls");
  // library.json: missing (an empty folder, a folder of other things),
  // newer, broken; a folder gone
  out.states = await inPage(async () => {
    const P = __kit.put, r = {};
    await __kit.dirAt("e");
    await P("j/holiday.jpg", 5);
    await P("n/library.json", '{"format": "flextight-library", "schema": 2, "more": 1}');
    await P("b1/library.json", "nope");
    await P("b2/library.json", '{"format": "other", "schema": 1}');
    await P("b3/library.json", '{"format": "flextight-library", "schema": 1, "x": 1}');
    await P("b4/library.json", '{"format": "flextight-library", "schema": "1"}');
    await P("b5/library.json/inside.txt", "a folder");
    await P("b6/library.json", '{"format": "flextight-library", "schema": 1}');
    await P("b6/scans", "a file");
    window.__calls = {};
    for (const k of ["e", "j", "n", "b1", "b2", "b3", "b4", "b5", "b6"])
      r[k] = await libOpen(await __kit.dirAt(k));
    const g = await __kit.dirAt("g");
    await __kit.rm("g");
    try {
      r.g = await libOpen(g);
    } catch (e) {
      r.g = { thrown: e.name, said: libErr(e) };
    }
    r.calls = { ...window.__calls };
    return r;
  });
  // card C's pick: IndexedDB keeps the library's handle, the old output
  // folder's key gone
  out.db = await inPage(async () => {
    const db = await libDB();
    await new Promise((y) => {
      const t = db.transaction("folders", "readwrite");
      t.objectStore("folders").put("an old output folder", "share");
      t.oncomplete = y;
    });
    window.__pick = "e";
    await libPick();
    const keys = await new Promise((y) => {
      const q = db.transaction("folders").objectStore("folders").getAllKeys();
      q.onsuccess = () => y(q.result);
    });
    return { keys, same: await (await libGet()).isSameEntry(await __kit.dirAt("e")),
             state: lib.state };
  });
  // libCreate in e (picked: not a library): scans/ and library.json; a
  // second Create refused; not in a newer one
  out.create = await inPage(async () => {
    window.__calls = {};
    await libCreate();
    const r = { state: lib.state, texts: await __kit.texts("e"), dirs: await __kit.dirs("e"),
                calls: { ...window.__calls } };
    r.again = await libCreate().then(() => "made", (e) => e.message);
    lib.dir = await __kit.dirAt("n");
    await libRefresh();
    r.newer = await libCreate().then(() => "made", (e) => e.message);
    r.newerText = (await __kit.texts("n"))["library.json"];
    return r;
  });
  // scan.json v4, strict: a valid scan, then one change each
  out.check = await inPage(async (s1) => {
    const r = { valid: await scanCheck(s1) }, c = (f) => {
      const o = JSON.parse(JSON.stringify(s1));
      f(o);
      return scanCheck(o);
    };
    r.missing = await c((o) => delete o.frames[0].focus);
    r.unknown = await c((o) => (o.frames[0].raw.extra = 1));
    r.bytes = await c((o) => (o.frames[0].raw.bytes = "10"));
    r.up = await c((o) => (o.frames[0].raw.file = "raw/../x.dng"));
    r.hidden = await c((o) => (o.frames[0].raw.file = "raw/.x.dng"));
    r.sha = await c((o) => (o.frames[0].raw.sha256 = "ab"));
    r.decision = await c((o) => (o.frames[0].decision = "maybe"));
    r.rotate = await c((o) => (o.frames[0].rotate = 45));
    r.cmyd = await c((o) => (o.frames[0].cmyd = [0, 0, 0]));
    r.created = await c((o) => (o.created = "2026-11-26 10:00"));
    r.code = await c((o) => (o.holder.code = "0a1f"));
    r.codeNone = await c((o) => (o.holder.code = "none"));
    r.twice = await c((o) => (o.frames[1].n = 1));
    r.jpeg = await c((o) => (o.jpeg = "yes"));
    r.frames = await c((o) => (o.frames = {}));
    r.thumb = await c((o) => (o.frames[0].out.thumb = "out/01.jpg"));
    r.focus = await c((o) => (o.frames[0].focus = { offset: -12, scale: 1.5, source: "search",
                                              sweep: [-20, 0, 20], stats: "" }));
    r.source = await c((o) => (o.frames[0].focus = { offset: 0, scale: 1, source: "guess",
                                               sweep: [], stats: "" }));
    // read as v4 (scanState): main's v2 (no dust anywhere), and a v2 the
    // dust page wrote before the focus search's (focus_checked, dust kept)
    const read = async (f) => {
      const o = JSON.parse(JSON.stringify(s1));
      f(o);
      const st = await scanState(JSON.stringify(o));
      return st.state !== "ok" ? st.why
        : JSON.stringify([st.scan.schema, st.scan.focus, "focus_checked" in st.scan,
                          st.scan.frames.map((x) => [x.dust, x.out && x.out.dust])]);
    };
    r.fromV2 = await read((o) => {
      o.schema = 2;
      for (const x of o.frames) {
        delete x.dust;
        if (x.out) delete x.out.dust;
      }
    });
    // a v3: its JPEGs' noise reduction their frames' own
    r.fromV3 = await (async () => {
      const o = JSON.parse(JSON.stringify(s1));
      o.schema = 3;
      for (const x of o.frames) if (x.out) delete x.out.detail;
      const st = await scanState(JSON.stringify(o));
      return st.state !== "ok" ? st.why
        : JSON.stringify([st.scan.schema, st.scan.frames.map((x) => x.out && x.out.detail)]);
    })();
    r.detail = await c((o) => (o.frames[0].out.detail = { nr_sensor: 1 }));
    r.fromDustV2 = await read((o) => {
      o.schema = 2;
      delete o.focus;
      o.focus_checked = true;
      o.frames[0].dust = true;
    });
    return r;
  }, s1);
  // scanName and scanWrite in the table's library (open, writable)
  out.write = await inPage(async (one) => {
    lib.dir = await __kit.dirAt("t");
    await libRefresh();
    const r = { state: lib.state }, said = (p) => p.then(() => "written", (e) => e.message);
    r.names = [await scanName("2026-11-26"), await scanName("2026-11-25"),
               await scanName("2026-11-27")];
    const before = await __kit.texts("t");
    window.__calls = {};
    r.broken = await said(scanWrite("2026-11-26_002", one));
    r.newer = await said(scanWrite("2026-11-26_006", one));
    r.noJson = await said(scanWrite("2026-11-25_010", one));
    r.unfit = await said(scanWrite("2026-11-26_001", Object.assign({}, one, { ppi: "x" })));
    r.untouched = JSON.stringify(await __kit.texts("t")) === JSON.stringify(before);
    r.refusedCalls = { ...window.__calls };
    // a new scan: its folder, raw/, out/thumbs/ and scan.json
    const id = await scanName("2026-11-26");
    r.id = id;
    r.made = await said(scanWrite(id, one, true));
    r.dirs = await __kit.dirs("t/scans/" + id);
    r.read = await scanRead(id);
    r.taken = await said(scanWrite(id, one, true));
    // five writes at once: one after another, in call order
    const ps = ["a", "b", "c", "d", "e"].map((look) =>
      said(scanWrite(id, Object.assign({}, one, { look }))));
    r.chain = await Promise.all(ps);
    r.last = (await scanRead(id)).scan.look;
    const f = "scans/" + id + "/scan.json";
    r.calls = window.__calls[f];
    r.peak = window.__peak[f];
    // its scan.json broken by hand: never written over
    await __kit.put("t/" + f, "{oops");
    r.overBroken = await said(scanWrite(id, one));
    r.brokenText = (await __kit.texts("t/scans/" + id))["scan.json"];
    // a library not open for writing (newer): nothing written
    lib.dir = await __kit.dirAt("n");
    await libRefresh();
    r.closed = await said(scanWrite("2026-11-26_001", one));
    return r;
  }, one);
}

// a folder on disk (dir) into OPFS as name/ (its files, by path), in
// pieces of LIB_PIECE bytes written at their offsets (__kit's folders)
const LIB_PIECE = 1 << 20;
async function libPut(dir, name) {
  const walk = (d, at = "") => readdirSync(d, { withFileTypes: true }).flatMap((e) =>
    e.isDirectory() ? walk(join(d, e.name), at + e.name + "/") : [at + e.name]);
  for (const path of walk(dir)) {
    const b = readFileSync(join(dir, path));
    for (let at = 0; at === 0 || at < b.length; at += LIB_PIECE)
      await ev(`(async()=>{const p=${JSON.stringify(name + "/" + path)},i=p.lastIndexOf("/"),
        d=await __kit.dirAt(p.slice(0,i)),w=await (await d.getFileHandle(p.slice(i+1),{create:true}))
        .createWritable({keepExistingData:${at > 0}});await w.seek(${at});
        const s=atob(${JSON.stringify(b.subarray(at, at + LIB_PIECE).toString("base64"))}),u=new Uint8Array(s.length);
        for(let k=0;k<s.length;k++)u[k]=s.charCodeAt(k);await w.write(u);await w.close()})()`);
  }
}
// the page's file reads seen: each File a handle gives is tagged with its
// path (in OPFS); a read of its bytes or a slice's (arrayBuffer, text,
// stream, bytes) and an object URL made of it (a thumb on screen) go to
// __reads as [how, path, offset, bytes]
const READS = `(()=>{if(window.__reads)return;window.__reads=[];
  const F=FileSystemFileHandle.prototype,gf=F.getFile,B=Blob.prototype,sl=B.slice;
  F.getFile=async function(){const p=await (await navigator.storage.getDirectory()).resolve(this),
    f=await gf.call(this);f.__path=p?p.join("/"):"?";f.__at=0;return f};
  B.slice=function(a,z,t){const b=sl.call(this,a,z,t);if(this.__path){const n=this.size,
    from=a===undefined?0:a<0?Math.max(n+a,0):Math.min(a,n);b.__path=this.__path;b.__at=this.__at+from}return b};
  for(const k of ["arrayBuffer","text","stream","bytes"]){const o=B[k];if(!o)continue;
    B[k]=function(...x){if(this.__path)__reads.push([k,this.__path,this.__at,this.size]);return o.apply(this,x)}}
  const cu=URL.createObjectURL;URL.createObjectURL=function(b){
    if(b&&b.__path)__reads.push(["url",b.__path,0,b.size]);return cu.call(URL,b)}})()`;
// the viewer as drawn: each scan's section (newest first) and its frames'
// tiles
const TILES = `[...document.querySelectorAll("#lib .vw-scan")].map(s=>({id:s.dataset.id,state:s.dataset.state,
  note:s.querySelector("p.note").textContent,unknown:(s.querySelector(".vw-unknown")||{}).textContent||"",
  frames:[...s.querySelectorAll("figure")].map(f=>{const i=f.querySelector("img"),b=f.querySelector("button");
    return {n:+f.dataset.n,state:f.dataset.state,img:i?i.naturalWidth+"x"+i.naturalHeight:"",
      act:b?b.textContent:"",st:f.querySelector(".vw-st").textContent,say:f.querySelector(".vw-say").textContent}})}))`;
// drawn: every section there and its thumbs loaded
const VW_DRAWN = (n) => `vw.busy===""&&document.querySelectorAll("#lib .vw-scan").length===${n}` +
  `&&[...document.querySelectorAll("#lib img")].every(i=>i.complete&&i.naturalWidth>0)`;
// frame n's button of scan id clicked (-> the buttons disabled at once:
// one render at a time), then its render through
async function vwClick(id, n) {
  const during = await ev(`(()=>{const s=[...document.querySelectorAll("#lib .vw-scan")].find(x=>x.dataset.id===${JSON.stringify(id)});
    s.querySelector('figure[data-n="${n}"] button').click();
    return [vw.busy,[...document.querySelectorAll('#lib [data-act="render"]')].every(b=>b.disabled)]})()`);
  await until('vw.busy===""', "render " + id + "/" + n, 120000);
  return during;
}
const scanText = (id) => `__kit.texts("lib/scans/${id}").then(t=>t["scan.json"])`;
// libviewer: the library (lib) into OPFS and picked (card C's library),
// then #lib: what it shows and every file it read (out.browse); frame 2 of
// 001 rendered (out.r2); frame 1 of 002, its raw one byte changed at the
// same size, rendered as it is (out.edited); 001's out/01.jpg deleted, the folder
// read again, frame 1 rendered (out.back); 003's scan.json at the end
// (out.newer); the writes of the whole run (out.calls); its look at 390
// and 1280 px (out.look)
async function libviewer(out) {
  await fsa("granted", "granted", "", R().sid, false);
  await bare();
  await ev(KIT);
  await libPut(R().lib, "lib");
  out.newerBefore = await ev(scanText("2026-11-26_003"));
  await ev('window.__pick="lib";libPick().then(()=>lib.state)');
  await ev(READS);
  await ev("window.__calls={}");
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(3), "the viewer", 60000);
  out.browse = { tiles: await ev(TILES), say: await ev('document.getElementById("vw-say").textContent'),
                 reads: await ev("__reads"), crumb: await ev('document.getElementById("crumb").textContent'),
                 nav: await ev('document.querySelector("nav [aria-current=page]").textContent') };
  out.look = { phone: await look1("library-390", 390, 844), wide: await look1("library-1280", 1280, 800) };
  await cdp("Emulation.clearDeviceMetricsOverride", {}, R().sid);
  // frame 2 of 001: not rendered: Render
  await ev("__reads.length=0");
  const during = await vwClick("2026-11-26_001", 2);
  await until(VW_DRAWN(3), "drawn after render", 30000);
  out.r2 = { during, tiles: await ev(TILES), reads: await ev("__reads"),
             scan: await ev(scanText("2026-11-26_001")) };
  out.r2.jpg = await fileB64("scans/2026-11-26_001/out/02.jpg");
  out.r2.thumb = await fileB64("scans/2026-11-26_001/out/thumbs/02.jpg");
  // frame 1 of 002: its raw changed at the same size (its bytes are not
  // checked): rendered as it is; its v1 scan.json written back as v3
  await ev("__reads.length=0");
  await vwClick("2026-11-26_002", 1);
  await until(VW_DRAWN(3), "drawn after the edited raw's render", 30000);
  out.edited = { tiles: await ev(TILES), calls: await ev("window.__calls"), reads: await ev("__reads"),
                 scan: await ev(scanText("2026-11-26_002")) };
  // 001's out/01.jpg deleted outside the page: not rendered, Render, back
  await ev('__kit.rm("lib/scans/2026-11-26_001/out/01.jpg")');
  await ev('document.getElementById("vw-again").click()');
  await until(VW_DRAWN(3) + '&&document.querySelector(\'#lib .vw-scan[data-id="2026-11-26_001"] figure[data-n="1"]\').dataset.state==="not rendered"',
              "not rendered", 30000);
  out.back = { gone: await ev(TILES) };
  await ev("__reads.length=0");
  await vwClick("2026-11-26_001", 1);
  await until(VW_DRAWN(3), "drawn after the render", 30000);
  out.back.tiles = await ev(TILES);
  out.back.reads = await ev("__reads");
  out.back.jpg = await fileB64("scans/2026-11-26_001/out/01.jpg");
  out.back.scan = await ev(scanText("2026-11-26_001"));
  out.newer = await ev(scanText("2026-11-26_003"));
  out.calls = await ev("window.__calls");
}

// landing: the output rows, then the look (each its own navigation;
// out.outrows, out.look)
// dustpv: dust removal on the preview (review.js pvDust; dust.js on the
// machine's GPU, FT_TEST_GPU=1: it refuses SwiftShader; with
// quixote/www/dust.bin): frame 1's box ticked, it prints from the
// cleaned copy (the engine's previewDusted 1), its line under the boxes
// says on which GPU, scan.json says so; unticked, as scanned again, the
// line empty
async function dustpv(out) {
  await previewEnd();
  await ev("startMs=1e9");
  await ev("pick(1)");
  out.before = await ev("dustOf(1)");
  out.t0 = await ev("performance.now()");
  await ev('document.getElementById("fdust").click()');
  await until('(async()=>dustOf(1)&&!pvDusting.size&&(await ft("previewDusted",1))===1)()', "frame 1 cleaned", 240000)
    .catch(async (e) => { throw new Error(e.message + " err: " + (await ev('pvDustErr.get(1)||""'))); });
  out.on = { box: await ev('document.getElementById("fdust").checked'), err: await ev('pvDustErr.get(1)||""'),
             said: await ev('document.getElementById("fds").textContent'), gpu: await ev("dustGpu"),
             ms: await ev("performance.now()") };
  await until(scanHas("F(1).dust===true"), "dust saved");
  await ev('document.getElementById("fdust").click()');
  await until('(async()=>!dustOf(1)&&!pvDusting.size&&(await ft("previewDusted",1))===0)()', "frame 1 as scanned", 60000);
  await until(scanHas("F(1).dust===false"), "dust off saved");
  out.off = { box: await ev('document.getElementById("fdust").checked'), said: await ev('document.getElementById("fds").textContent') };
}
async function landing(out) {
  await outrows(out.outrows = {});
  await look(out.look = {});
}

const MODES = { dustpv, full, replay, reopen, batch, fail, viewer, live, landing, library, libviewer, mapok, mapsearch, mapnear, peekoff, edge, speed, edits: framesMode, edits2: frames2Mode, races, folder, livestop, qsswitch, slowfolder, short, recover };
async function run(out) {
  if (!["landing", "library", "libviewer"].includes(R().mode))
    await scan(out);
  await MODES[R().mode](out);
}

// one run in its own store, its answer a line once it ends
async function one(cmd) {
  const out = {};
  let err = null;
  try {
    ({ browserContextId: R().ctx } = await cdp("Target.createBrowserContext"));
    R().sid = await tab();
    await run(out);
  } catch (e) {
    err = String(e && e.stack || e);
  }
  if (R().ctx)
    await cdp("Target.disposeBrowserContext", { browserContextId: R().ctx }).catch(() => {});
  process.stdout.write(JSON.stringify(err ? { id: cmd.id, err } : { id: cmd.id, out }) + "\n");
}

try {
  await connect();
  // the runs under way: stdin's end waits for them
  const going = new Set();
  for await (const line of createInterface({ input: process.stdin })) {
    if (!line.trim()) continue;
    const cmd = JSON.parse(line);
    const p = run0.run({ ...cmd }, () => one(cmd));
    going.add(p);
    p.finally(() => going.delete(p));
  }
  await Promise.all(going);
} catch (e) {
  console.error(String(e && e.stack || e));
  process.exitCode = 1;
} finally {
  try { ws && ws.close(); } catch (e) {}
  proc.kill();
  await sleep(200);
  rmSync(prof, { recursive: true, force: true });
}
