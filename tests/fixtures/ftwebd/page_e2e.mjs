// SPDX-License-Identifier: GPL-2.0-or-later
import { spawn } from "node:child_process";
import { mkdtempSync, readFileSync, readdirSync, existsSync, rmSync, writeFileSync, appendFileSync, openSync, readSync, fstatSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { createInterface } from "node:readline";
import { AsyncLocalStorage } from "node:async_hooks";

const [chrome, pageClockFile] = process.argv.slice(2);
const pageClock = openSync(pageClockFile, "r");
const WALL_MS_THEN_PAGE_MS = new BigUint64Array(2);
function pageMs() {
  readSync(pageClock, WALL_MS_THEN_PAGE_MS, 0, WALL_MS_THEN_PAGE_MS.byteLength,
           fstatSync(pageClock).size - WALL_MS_THEN_PAGE_MS.byteLength);
  return Number(WALL_MS_THEN_PAGE_MS[1]);
}
const run0 = new AsyncLocalStorage();
const R = () => run0.getStore();
const releaseGatedStream = () => rmSync(R().gate, { force: true });
const holdNextStreamAtGate = () => writeFileSync(R().gate, "");
const keepSweepsWaitingForTheirFocusAnswer = () => writeFileSync(R().hold, "");
const letFocusAnswersThrough = () => rmSync(R().hold, { force: true });
const prof = mkdtempSync(join(tmpdir(), "ftweb-e2e-"));
const WEBGPU = process.env.FT_TEST_GPU === "1"
  ? ["--enable-unsafe-webgpu", "--ignore-gpu-blocklist", "--use-gl=angle",
     "--use-angle=gl-egl", "--enable-features=Vulkan"]
  : ["--disable-gpu", "--enable-unsafe-webgpu"];
const SANDBOX_OFF_AS_CHROMIUM_REFUSES_IT_TO_ROOT_IN_CI_CONTAINERS =
  process.getuid?.() === 0 ? ["--no-sandbox"] : [];
const proc = spawn(chrome, ["--headless=new", "--remote-debugging-port=0",
  "--user-data-dir=" + prof, "--no-first-run", "--no-default-browser-check",
  "--window-size=1100,900", ...WEBGPU,
  "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
  "--disable-backgrounding-occluded-windows",
  ...SANDBOX_OFF_AS_CHROMIUM_REFUSES_IT_TO_ROOT_IN_CI_CONTAINERS, "about:blank"],
  { stdio: ["ignore", "ignore", "inherit"] });
process.on("SIGTERM", () => {
  proc.kill();
  rmSync(prof, { recursive: true, force: true });
  process.exit(1);
});
const lookAgainIn = ms => new Promise(r => setTimeout(r, ms));
async function sleep(ms) {
  const end = pageMs() + ms;
  while (pageMs() < end) await lookAgainIn(20);
}
let ws, seq = 0;
const pending = new Map(), networkRequests = [];

async function connect() {
  const f = join(prof, "DevToolsActivePort");
  for (const end = pageMs() + 10000; pageMs() < end && !existsSync(f);) await lookAgainIn(50);
  const [port, path] = readFileSync(f, "utf8").split("\n");
  ws = new WebSocket("ws://127.0.0.1:" + port + path);
  await new Promise((y, n) => { ws.onopen = y; ws.onerror = n; });
  ws.onmessage = m => {
    const d = JSON.parse(m.data);
    if (d.id && pending.has(d.id)) {
      const [y, n] = pending.get(d.id);
      pending.delete(d.id);
      d.error ? n(new Error(JSON.stringify(d.error))) : y(d.result);
    } else if (d.method === "Network.requestWillBeSent") networkRequests.push(d);
    else if (d.method === "Target.attachedToTarget") startAttachedTarget(d.sessionId, d.params);
  };
}
const workerPatches = new Map();
async function startAttachedTarget(tabSession, { sessionId, targetInfo }) {
  const expression = workerPatches.get(tabSession);
  if (targetInfo.type === "worker" && expression)
    await cdp("Runtime.evaluate", { expression }, sessionId).catch((e) => console.error("worker patch failed:", e.message));
  await cdp("Runtime.runIfWaitingForDebugger", {}, sessionId).catch(() => {});
}
const cdp = (method, params = {}, sessionId) => new Promise((y, n) => {
  pending.set(++seq, [y, n]);
  ws.send(JSON.stringify({ id: seq, method, params, sessionId }));
});

const WITHOUT_WEBGPU = "delete WorkerNavigator.prototype.gpu";
const SOFTWARE_GPU_AS_HARDWARE = `(()=>{const proto=Object.getPrototypeOf(navigator.gpu),ask=proto.requestAdapter;
proto.requestAdapter=async function(...a){const adapter=await ask.apply(this,a);
if(adapter){Object.defineProperty(adapter,"info",{configurable:true,
value:{vendor:"test",architecture:"",device:"",description:"test hardware adapter",isFallbackAdapter:false}});
Object.defineProperty(adapter,"isFallbackAdapter",{configurable:true,value:false})}return adapter}})()`;
async function patchWorkers(sessionId, expression) {
  workerPatches.set(sessionId, expression);
  await cdp("Target.setAutoAttach", { autoAttach: true, waitForDebuggerOnStart: true, flatten: true }, sessionId);
}
const SEED_SKIP_DEVELOPMENT_OFF_ONCE =
  '(()=>{if(!sessionStorage.seeded){sessionStorage.seeded="1";localStorage.skipDevelopment="0"}})()';
const TIMES_THE_SCANNERS_WAIT_FOR_THE_PAGE = "reopen";
const isTheSoftwareGpuLeftAsItIs = (mode) => mode === "softgpu" ||
  (mode === TIMES_THE_SCANNERS_WAIT_FOR_THE_PAGE && process.env.FT_TEST_GPU !== "1");
async function newTabWithOwnSession() {
  const { targetId } = await cdp("Target.createTarget", { url: "about:blank",
    browserContextId: R().ctx, newWindow: true, width: 1100, height: 900 });
  const { sessionId } = await cdp("Target.attachToTarget", { targetId, flatten: true });
  await cdp("Runtime.enable", {}, sessionId);
  await cdp("Page.enable", {}, sessionId);
  const mode = R().mode;
  if (mode === "nogpu") await patchWorkers(sessionId, WITHOUT_WEBGPU);
  else if (!isTheSoftwareGpuLeftAsItIs(mode) && process.env.FT_TEST_GPU !== "1") await patchWorkers(sessionId, SOFTWARE_GPU_AS_HARDWARE);
  if (mode === "nogpu" || mode === "softgpu")
    await cdp("Page.addScriptToEvaluateOnNewDocument", { source: SEED_SKIP_DEVELOPMENT_OFF_ONCE }, sessionId);
  return sessionId;
}
async function ev(expr, s = R().sid) {
  const r = await cdp("Runtime.evaluate", { expression: expr, awaitPromise: true,
                                            returnByValue: true }, s);
  if (r.exceptionDetails) throw new Error(expr + ": " + JSON.stringify(r.exceptionDetails));
  return r.result.value;
}
const afterQueueTableSync = (expr) => "(async()=>{while(qStale())await qSync();return " + expr + "})()";
async function until(expr, what, ms = 60000, s = R().sid) {
  let thrown = "";
  for (const end = pageMs() + ms; pageMs() < end;) {
    const v = await ev(expr, s).catch(e => { thrown = e.message; return false; });
    if (v) return v;
    await lookAgainIn(100);
  }
  const st = await ev('(document.getElementById("rst")||document.getElementById("st")).textContent', s);
  const log = await ev('typeof logLines!=="undefined"?logLines.join("\\n"):""', s);
  const dbg = await ev('(async()=>JSON.stringify({tk:[...stripTasksById.values()].map(j=>({id:j.id,kind:j.kind,name:j.name,state:j.state,closed:j.closed,srv:j.srv,td:j.td?{st:j.td.state,why:j.td.why,retry:j.td.retry,parts:Object.keys(j.td.parts).map(k=>[k,j.td.parts[k].lineCount,j.td.parts[k].lines,j.td.parts[k].whole])}:null})),framesWithDngInLibrary,dec,q:await api("/api/tasks").catch(e=>String(e)),fz:typeof focusTakenWithHalfDof!=="undefined"?focusTakenWithHalfDof:null,qsw:(document.getElementById("qsw")||{}).textContent,failed:typeof framesToRetry==="object"?[...framesToRetry]:null,wr:typeof writersByWindowTask==="object"?[...writersByWindowTask.keys()]:null}))()', s).catch(e=>String(e));
  throw new Error("timed out: " + what + " (status: " + st + ")\n" + thrown.slice(0, 400) + "\nDBG " + dbg + "\n" + String(log).slice(-800));
}
async function reload(s = R().sid, query = "granted") {
  if ((R().fsa || {})[s]) await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker(query, "granted", "", s, false);
  await ev("window.__stale=1", s);
  await cdp("Page.reload", {}, s);
  for (const end = pageMs() + 30000; pageMs() < end;) {
    if (await ev('!window.__stale && document.readyState !== "loading"', s).catch(() => false))
      return;
    await lookAgainIn(50);
  }
  throw new Error("timed out: reload");
}
const key = (k, s = R().sid) => ev('dispatchEvent(new KeyboardEvent("keydown",{key:' + JSON.stringify(k) + '}))', s);
const mouse = (type, x, y, clickCount = 1) => cdp("Input.dispatchMouseEvent", { type, x, y, button: "left",
  buttons: type === "mouseReleased" ? 0 : 1, clickCount }, R().sid);
const pressRealKey = async (name) => {
  for (const type of ["keyDown", "keyUp"])
    await cdp("Input.dispatchKeyEvent", { type, key: name, code: name,
      windowsVirtualKeyCode: { ArrowLeft: 37, ArrowRight: 39 }[name] }, R().sid);
};
const sliderAt = (box, name, share) => ev(`(()=>{const i=document.querySelector('#${box} input[aria-label="${name}"]');
  i.scrollIntoView({block:"nearest"});const r=i.getBoundingClientRect();return [r.left+r.width*${share},r.top+r.height/2]})()`);
async function dragSlider(box, name, fromShare, toShare) {
  const [x0, y] = await sliderAt(box, name, fromShare), [x1] = await sliderAt(box, name, toShare);
  await mouse("mousePressed", x0, y);
  for (let i = 1; i <= 8; i++) await mouse("mouseMoved", x0 + (x1 - x0) * i / 8, y);
  await mouse("mouseReleased", x1, y);
}
async function doubleClickSlider(box, name) {
  const [x, y] = await sliderAt(box, name, 0.5);
  for (const count of [1, 2]) {
    await mouse("mousePressed", x, y, count);
    await mouse("mouseReleased", x, y, count);
  }
}
const slidersIn = (box) => ev(`Object.fromEntries([...document.querySelectorAll("#${box} .sl")]
  .filter((r)=>r.offsetParent).map((r)=>[r.querySelector("i").textContent,
    [r.querySelector("b").textContent,+r.querySelector("input").value]]))`);
const BIG_LEFT_QUARTER_OF_FRAME_INSIDE_THE_HANDLES = '(async()=>{await new Promise(requestAnimationFrame);' +
  'const S=toScreen(frame(sel)),inset=8*devicePixelRatio,' +
  'd=document.getElementById("big").getContext("2d").getImageData(Math.ceil(S.x+inset),Math.ceil(S.y+inset),' +
  'Math.floor(S.w/4-inset),Math.floor(S.h-2*inset)).data;let h=0;for(let i=0;i<d.length;i++)h=(h*31+d[i])>>>0;return h})()';
async function dragSelectedRightEdgeLeft(leftCssPx, whileHeld = async () => {}) {
  const [x, y] = await ev('(()=>{const S=toScreen(frame(sel)),c=document.getElementById("big"),' +
    'r=c.getBoundingClientRect(),k=r.width/c.width;return [r.left+(S.x+S.w)*k,r.top+(S.y+S.h/2)*k]})()');
  await mouse("mousePressed", x, y);
  for (let i = 1; i <= 5; i++) await mouse("mouseMoved", x - leftCssPx * i / 5, y);
  await whileHeld();
  await mouse("mouseReleased", x - leftCssPx, y);
}
const SCAN_JSON = '(async()=>{try{const p=await libPlace(cur),d=await (await (await (await navigator.storage.getDirectory())' +
  '.getDirectoryHandle("lib")).getDirectoryHandle("scans")).getDirectoryHandle(p.folder);' +
  'return JSON.parse(await (await (await d.getFileHandle(p.record)).getFile()).text())}catch(e){return null}})()';
const SCAN_NOW = '(async()=>{await scanFlush();await (scanWriteQueues.get(cur)||Promise.resolve()).catch(()=>{});' +
  'return ' + SCAN_JSON + '})()';
const scanHas = (test) => SCAN_JSON + '.then(s=>{if(!s)return false;const F=n=>s.frames.find(f=>f.n===n)||{};' +
  'return !!(' + test + ')})';
const scanNow = (s = R().sid) => ev(SCAN_NOW, s);
const decIs = (n, d) => scanHas('F(' + n + ').decision===' + JSON.stringify(d));
const printIs = (n, cmyd, rotate) => scanHas('F(' + n + ').cmyd.join(" ")===' + JSON.stringify(cmyd) +
  '&&F(' + n + ').rotate===' + rotate);
const OPFS_DIR = s => '(await (await navigator.storage.getDirectory()).getDirectoryHandle("strips")).getDirectoryHandle(encodeURIComponent(' + JSON.stringify(s) + '))';
const opfsLs = s => `(async()=>{const r=[];let d;try{d=await ${OPFS_DIR(s)}}catch(e){return r}
 for await(const [n,h] of d.entries()){let b;try{b=new Uint8Array(await (await h.getFile()).arrayBuffer())}catch(e){r.push({name:decodeURIComponent(n),size:-1,end:false});continue}
 const v=new DataView(b.buffer);let at=0,t=0;while(at+9<=b.length){const k=v.getUint32(at+5,true);if(at+9+k>b.length)break;t=b[at];at+=9+k}
 r.push({name:decodeURIComponent(n),size:b.length,end:t===5})}return r})()`;
const OPFS_SAVE_SLICE_BYTES = 3 << 20;
async function opfsSave(s, name, key) {
  const n = await ev(`(async()=>{let d;try{d=await ${OPFS_DIR(s)}}catch(e){return -1}
    for await(const [k,h] of d.entries())if(k.startsWith(encodeURIComponent(${JSON.stringify(name)})+"@")){window.__of=new Uint8Array(await (await h.getFile()).arrayBuffer());return __of.length}
    return -1})()`);
  if (n < 0) return null;
  const f = join(R().dl, "opfs-" + key + ".rec");
  writeFileSync(f, "");
  for (let at = 0; at < n; at += OPFS_SAVE_SLICE_BYTES)
    appendFileSync(f, Buffer.from(await ev(`(()=>{const b=__of.subarray(${at},${at + OPFS_SAVE_SLICE_BYTES});let t="";for(let i=0;i<b.length;i+=32768)t+=String.fromCharCode.apply(null,b.subarray(i,i+32768));return btoa(t)})()`), "base64"));
  await ev("window.__of=null");
  return f;
}
const tasksNow = '[...stripTasksById.values()].filter(j=>j.kind!=="preview").map(j=>[j.id,j.state,j.frames,j.name]).sort((a,b)=>a[0]-b[0])';
const badges = ns => ev("[" + ns + '].map(n=>drawnFrameMarks.find(m=>m.n===n).state)');
const labels = () => ev("drawnFrameMarks.map(m=>m.text)");
const markIs = (n, s) => 'drawnFrameMarks.some(m=>m.n===' + n + '&&m.state===' + JSON.stringify(s) + ')';
const pick = async n => { await ev("pick(" + n + ")"); await until("sel === " + n, "frame " + n); };
async function openLandingAndOutputRows() {
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('document.getElementById("oq-say") && document.getElementById("oq-say").textContent', "landing and output rows");
}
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
      window.__closed[n]=typeof stripTasksById==="object"&&[...stripTasksById.values()].some(j=>j.kind==="scan"&&j.td&&j.td.state==="open")};
    w.abort=async r=>{window.__aborts++;window.__open[n]--;return ab(r)};
    return w;
  };
})()`;
async function stubFileSystemAccessAsHeadlessChromiumShowsNoPicker(query = "granted", request = "granted", fail = "", s = R().sid, now = true) {
  const ids = R().fsa || (R().fsa = {});
  if (ids[s]) await cdp("Page.removeScriptToEvaluateOnNewDocument", { identifier: ids[s] }, s);
  ids[s] = (await cdp("Page.addScriptToEvaluateOnNewDocument",
                      { source: FSA(query, request, fail) }, s)).identifier;
  if (now) await ev(FSA(query, request, fail), s);
}
const LISTINGS_STARTED_OVER_WHEN_A_FILE_IS_BEING_SAVED = 20;
const LIB_LS = (name = "lib") => `(async()=>{let r={};
  const walk=async(d,at)=>{for await(const [n,h] of d.entries()){
    if(h.kind==="directory"){await walk(h,at+n+"/");continue}
    const f=await h.getFile();r[at+n]={size:f.size,text:/\\.(txt|json)$/.test(n)?await f.text():""}}};
  let d;try{d=await (await navigator.storage.getDirectory()).getDirectoryHandle(${JSON.stringify(name)})}catch(e){return r}
  for(let left=${LISTINGS_STARTED_OVER_WHEN_A_FILE_IS_BEING_SAVED};;left--)
    try{r={};await walk(d,"");break}
    catch(e){if(!left||!/^(NotFound|NotReadable)Error$/.test(e.name))throw e;await new Promise(y=>setTimeout(y,50))}
  return Object.fromEntries(Object.entries(r).sort((a,b)=>a[0]<b[0]?-1:1))})()`;
const LIB_NAMES = LIB_LS() + ".then(r=>Object.keys(r))";
const WR_IDLE = "Promise.all([...writerFinishedByKey.values()])";
const fileB64 = (n, name = "lib") => ev(`(async()=>{try{
  let d=await (await navigator.storage.getDirectory()).getDirectoryHandle(${JSON.stringify(name)});
  const p=${JSON.stringify(n)}.split("/");for(const x of p.slice(0,-1))d=await d.getDirectoryHandle(x);
  const u=new Uint8Array(await (await (await d.getFileHandle(p[p.length-1])).getFile()).arrayBuffer());
  let s="";for(let i=0;i<u.length;i+=8192)s+=String.fromCharCode.apply(null,u.subarray(i,i+8192));
  return btoa(s)}catch(e){return null}})()`);
const COUNT_WORKER_CALLS = `window.__ops||(()=>{window.__ops={};window.__seq=[];const op={};
const p=W.postMessage.bind(W),o=W.onmessage;
W.postMessage=(m,t)=>{op[m.id]=m.op;const c=k=>__ops[k]=(__ops[k]||0)+1;c(m.op);
if(m.a&&typeof m.a[0]==="number")c(m.op+":"+m.a[0]);__seq.push(">"+m.op);p(m,t||[]);
if(m.op==="streamFeed"){c("feeds");if(m.a[0].byteLength===0)c("moved")}};
W.onmessage=e=>{__seq.push("<"+op[e.data.id]);o(e)}})()`;
const OPS0 = '(Object.keys(__ops).forEach(k=>delete __ops[k]),__seq.length=0)';
const OPS = '({...__ops})';
const IDLE = 'calls.size===0&&!(typeof render==="object"&&render.busy)' +
  '&&!(typeof pre==="object"&&(preBusy||pre.length))';
const COUNT_API_CALLS = 'api.__n||(()=>{const a=api;window.__in=window.__in||0;window.__last=Date.now();' +
  'api=(...x)=>{__in++;__last=Date.now();return a(...x).finally(()=>{__in--;__last=Date.now()})};api.__n=1})()';
async function quiet(quietPastDebouncedSavesMs = 700, max = 60000) {
  await ev(COUNT_API_CALLS);
  const t0 = await ev("Date.now()");
  await until(IDLE + "&&__in===0&&Date.now()-Math.max(__last," + t0 + ")>=" + quietPastDebouncedSavesMs, "quiet", max);
}

const STUB_WAKE_LOCK = '(()=>{window.__wake={req:0,rel:0,held:0};Object.defineProperty(navigator,"wakeLock",{configurable:true,value:{request:async()=>{__wake.req++;__wake.held=1;const s={_l:[],addEventListener(e,f){s._l.push(f)},release:async()=>{__wake.rel++;__wake.held=0;s._l.forEach(f=>f())}};return s}}})})()';
const COUNTDOWN_NEVER_ENDS = "countdownMs=1e9";
const MODES_WITHOUT_PROBE = ["wideframe", "probeoff", "stuckfolder", "blocksitself", "short", "recover", "cutnext", "goneunseen", "gonebackoff", "stopthenadd", "stopthenscan", "scanincountdown", "stopsaving", "stopended", "nextscan", "strandedsave", "takeoverleft", "takeoverlibraries", "reloadmidscan", "tasksunread", "takeoversaving"];
const landingSkip = () => ev('(()=>{const s=document.getElementById("skipdev"),h=document.getElementById("webgpuhow");' +
  'return {pressed:s.getAttribute("aria-pressed"),disabled:s.disabled,title:s.title,howHidden:h.hidden,' +
  'howHref:h.href,stored:ls("skipDevelopment")}})()');
const HOLDER_PICKED = '(()=>{const h=document.getElementById("holder");return [h.value,h.selectedOptions[0].textContent]})()';
const pickHolder = id => ev('(()=>{const h=document.getElementById("holder");h.value=' + JSON.stringify(id) + ';h.dispatchEvent(new Event("change"))})()');
async function scan(out) {
  await landAndPick(out);
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  out.strip = await ev("cur");
  out.folder = await ev("location.hash.slice(3)");
  await until('typeof liveBar === "object" && liveBar.line > 0', "live rows", 30000);
  await until('frames.length >= 1 && sel === 1 && document.getElementById("big").width > 0', "first frame", 30000);
  out.mid = await ev('({open: !!pvOpen(), frames: frames.length})');
  out.f1Mid = await ev("JSON.stringify(frame(1))");
}
const KEEP_THE_TASKS_POSTED = '(()=>{window.tasksPosted=[];const f0=window.fetch;window.fetch=(u,o)=>{' +
  'if(String(u)==="/api/tasks"&&o&&o.method==="POST")tasksPosted.push(JSON.parse(o.body));return f0(u,o)}})()';
async function landAndPick(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('document.getElementById("em").options.length > 0', "landing");
  await ev(KEEP_THE_TASKS_POSTED);
  await ev(STUB_WAKE_LOCK);
  await until('!!document.getElementById("oq-choose")', "library rows");
  await ev('document.getElementById("oq-choose").click()');
  await until('!document.getElementById("oq-create").hidden || outReady()', "library chosen");
  if (!(await ev("outReady()"))) await ev('document.getElementById("oq-create").click()');
  await until('outReady() && !document.getElementById("scan").disabled', "library created");
  await until('document.getElementById("holder").options.length > 1', "holders");
  out.holder = await ev('document.getElementById("holder").selectedOptions[0].textContent');
  await until('/no scans yet/.test(document.getElementById("recent").textContent)', "recent scans", 30000);
  out.recent = await ev('document.getElementById("recent").textContent');
  out.token = await ev("sessionToken");
  if (R().ppi !== null) await ev('ls("ppi","' + (R().ppi || 525) + '")');
  await pickHolder(R().holder);
  if (!MODES_WITHOUT_PROBE.includes(R().mode)) await ev('ls("focusProbeBeforeScan","1");toggleSet(document.getElementById("probe"),true)');
  if (R().mode !== "nogpu" && !isTheSoftwareGpuLeftAsItIs(R().mode)) await until('!document.getElementById("skipdev").disabled', "skip development enabled");
  if (R().mode === "nogpu") out.landingSkip = await landingSkip();
  await ev('(()=>{const s=document.getElementById("skipdev");if(toggleOn(s)!==' + (R().mode === "stuckfolder") + ')s.click()})()');
}
const previewEnd = () => until('!pvOpen() && scanHasPageJob && frames.length === 6 && drawnFrameMarks.length === 6', "preview end", 90000);

async function full(out) {
  await ev("keepSpoolsForTests=1");
  await ev(COUNTDOWN_NEVER_ENDS);
  out.scanFile = await ev(SCAN_JSON);
  for (const k of ["w", "w", "d"]) await key(k);
  await until('[...document.querySelectorAll("#keys [data-slider^=cmyd] b")].map(b=>b.textContent).join() === "+2,-1,0,0"', "clicks");
  await key("g");
  await until(printIs(1, "2 -1 0 0", 90), "frame 1 saved");
  await key("Enter");
  await until(decIs(1, "confirmed"), "frame 1 confirmed");
  out.confirmedMid = await ev("!!pvOpen()");
  releaseGatedStream();
  await until("sel === 2", "next frame");
  await ev('localStorage.setItem("keys","dvorak")');
  await key("i");
  await key("'");
  await until('[...document.querySelectorAll("#keys [data-slider^=cmyd] b")].map(b=>b.textContent).join() === "0,0,0,+1"', "dvorak D+");
  await ev('(()=>{const n=document.getElementById("name");n.value="dog";n.dispatchEvent(new Event("change"))})()');
  await until(scanHas('F(2).name==="dog"&&F(2).cmyd.join(" ")==="0 0 0 1"&&F(2).rotate===90'), "frame 2 saved");
  await key("Enter");
  await until("sel === 3", "frame 3");
  await previewEnd();
  out.f1End = await ev("JSON.stringify(frame(1))");
  out.state1 = await ev(afterQueueTableSync("stateOf(frame(1))"));
  out.labelsEnd = await labels();
  out.statesEnd = await ev(afterQueueTableSync("frames.map(f=>stateOf(f))"));
  out.noThumbs = await ev('!document.getElementById("thumbs") && !document.querySelector(".th")');
  out.previewJob = (await scanNow()).detected;
  await ev("pick(3)");
  out.before = (await scanNow()).job;
  out.keptHalfBeforeDrag = await ev(BIG_LEFT_QUARTER_OF_FRAME_INSIDE_THE_HANDLES);
  await dragSelectedRightEdgeLeft(40, async () => {
    await until("drag && drag.moved && bigPrint", "crop drag drawn");
    out.keptHalfWhileDragged = await ev(BIG_LEFT_QUARTER_OF_FRAME_INSIDE_THE_HANDLES);
  });
  await until(scanHas('s.job!==' + JSON.stringify(out.before)), "crop kept");
  out.after = (await scanNow()).job;
  await key("Enter");
  await until("sel === 4", "frame 4");
  await pick(5);
  await key("m");
  await until(scanHas('F(5).decision==="pending"&&F(5).ppi===525&&F(5).focus_probe===0'), "5 no probe");
  out.panel5 = await ev('({ppi: document.getElementById("fppi").value, probe: toggleOn(document.getElementById("fprobe")), off: document.getElementById("fppi").disabled})');
  await pick(6);
  await key("m");
  await until(scanHas('F(6).decision==="pending"&&F(6).ppi===525&&F(6).focus_probe===0'), "6 no probe");
  out.halfBefore = (await badges([6]))[0];
  await key("Enter");
  await until(decIs(6, "confirmed"), "6 confirmed");
  out.halfState = (await badges([6]))[0];
  await pick(4);
  await key("x");
  await until("sel === 5", "frame 5");
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent+" |band "+(focusTakenWithHalfDof&&focusTakenWithHalfDof[2]))).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})');
  await ev("window.plotted=0;{const p0=plot;plot=()=>{plotted=!document.getElementById(\"fz\").hidden||1;p0()}}");
  await ev("countdownMs=300");
  await key("Enter");
  await until('!document.getElementById("toast").hidden || [...stripTasksById.values()].some(j=>j.kind==="scan")', "starting toast");
  await until('[...stripTasksById.values()].some(j=>j.kind==="scan"&&j.srv==="running")', "a window running", 60000);
  out.wakeScan = await ev("({...__wake})");
  await until('[...stripTasksById.values()].filter(j=>j.kind==="scan").length === 4 && [1, 2, 3, 5].every(n=>framesWithDngInLibrary.includes(n)) && [...stripTasksById.values()].every(j=>j.closed)', "windows landed", 180000);
  await ev(WR_IDLE);
  out.tasks = await ev('[...stripTasksById.values()].filter(j=>j.kind==="scan").sort((a,b)=>a.id-b.id).map(j=>({id:j.id,name:j.name,body:j.body,keys:j.keys,state:j.state,src:j.src,scan:j.scan,step:j.step,more:j.more,found:j.found||null}))');
  out.scanLanded = await scanNow();
  out.map = await ev('get("/api/focusmap")');
  out.landed1 = await ev("framesWithDngInLibrary.slice()");
  out.states = await ev(afterQueueTableSync("frames.map(f=>stateOf(f))"));
  out.labelsLanded = await labels();
  out.plot = await ev("!!plotted");
  await until('(document.getElementById("qsw").textContent.match(/ saved/g)||[]).length === 5', "live written", 60000).catch(() => {});
  await scanNow();
  out.live = { said: await ev('document.getElementById("qsw").textContent'),
               err: await ev('document.getElementById("qsw").classList.contains("err")'),
               files: await ev(LIB_NAMES) };
  out.dng1 = await fileB64("scans/" + out.folder + "/raw/1_01.dng");
  out.jpg1 = await fileB64("scans/" + out.folder + "/out/1_01.jpg");
  await ev("frameProbeOverride[1]=0");
  await pick(1);
  await dragSelectedRightEdgeLeft(20);
  await until('document.getElementById("dlg").open', "rescan dialog");
  out.question = await ev('document.getElementById("dq").textContent');
  await cdp("Input.dispatchKeyEvent", { type: "keyDown", key: "r", text: "r" }, R().sid);
  await until('[...stripTasksById.values()].filter(j=>j.kind==="scan").length === 5', "rescan posted", 30000);
  await until('[...stripTasksById.values()].every(j=>j.closed) && !rescan.size', "rescan landed", 90000);
  out.focusFileEnd = (await scanNow()).focus;
  await ev(WR_IDLE);
  out.keymapText = await ev('(()=>{keymap();const t=document.getElementById("km").textContent;keymap();return t})()');
  out.rescanTask = await ev('[...stripTasksById.values()].filter(j=>j.kind==="scan").sort((a,b)=>b.id-a.id).map(j=>({name:j.name,frames:j.frames,focus:j.body.focus,window:j.body.window}))[0]');
  out.landed = await ev("framesWithDngInLibrary.slice()");
  out.seen = await ev("stSeen");
  out.scanLast = await scanNow();
  out.filesLast = await ev(LIB_NAMES);
  out.opfs = (await ev(opfsLs(out.strip))).map(f => f.name);
  out.win1 = await opfsSave(out.strip, out.tasks[0].name, "win1");
  await until("!__wake.held", "wake lock released", 10000).catch(() => {});
  out.wakeEnd = await ev("({...__wake})");
  out.tasksPosted = await ev("tasksPosted");
}

async function replay(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await key("w");
  await until(printIs(1, "1 0 0 0", 0), "frame 1 clicked");
  await key("Enter");
  await until(decIs(1, "confirmed"), "frame 1 confirmed");
  out.confirmedMid = await ev("!!pvOpen()");
  out.pvJobMid = (await scanNow()).detected;
  out.pvId = await ev('pvOpen().id');
  out.linesMid = await ev("liveBar.line");
  await reload();
  await until('typeof frames === "object" && frames.length >= 1 && frame(1) && !!pvOpen()', "replayed", 30000);
  releaseGatedStream();
  await ev(COUNTDOWN_NEVER_ENDS);
  out.f1After = await ev("JSON.stringify(frame(1))");
  out.state1 = await ev(afterQueueTableSync("stateOf(frame(1))"));
  out.clicks1 = await ev('ft("printGet",1)');
  await previewEnd();
  out.nf = await ev("frames.length");
  out.marksN = await ev("drawnFrameMarks.length");
  const sc = await scanNow();
  out.job = sc.job;
  out.pvJob = sc.detected;
  out.f1End = await ev("JSON.stringify(frame(1))");
  out.linesEnd = await ev("liveBar.line");
  out.pvRecs = await opfsSave(out.strip, "strip", "pv");
  await again(out.again = {});
}

async function reopen(out) {
  await previewEnd();
  out.pvId = await ev('[...stripTasksById.values()].find(j=>j.kind==="preview").id');
  out.nfBefore = await ev("frames.length");
  out.barBefore = await ev(barNow);
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden', "landing");
  await ev('fetch("/_proxy/mark")');
  await ev('location.hash="s="+encodeURIComponent(' + JSON.stringify(out.strip) + ')');
  await until('cur && openScanId === cur && frames.length === 6 && pvImg && drawnFrameMarks.length === 6', "reopened", 30000);
  out.nf = await ev("frames.length");
  await reload();
  await until('typeof frames === "object" && frames.length === 6 && pvImg && drawnFrameMarks.length === 6', "reloaded", 30000);
  out.nfReload = await ev("frames.length");
  out.said = await ev('document.getElementById("rst").textContent');
  out.pvRecs = await opfsSave(out.strip, "strip", "pv");
  await missing(out.missing = {}, out.strip);
}

async function missing(out, strip) {
  await previewEnd();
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

const HOLD_QUEUE_HEAD_WAITING_FOR_A_FOCUS_ANSWER = '(async()=>{return (await post("/api/tasks",{strip:"zz-block",kind:"scan",name:"blk",' +
  'window:{x:5000,y:5000,w:2000,h:1000,ppi:1000,bin:0},focus:{sweep:[-500,0,500],crop:{x:5000,y:5000,w:200,h:500}},frames:[],then:"wait",holder:"24x217"})).id})()';

const BLOCKER_HELD = (id) => '(async()=>{const t=(await api("/api/tasks")).tasks.find(t=>t.id===' + id + ');return t?t.state:"gone"})()';
async function holdQueueHead(out) {
  out.blocker = await ev(HOLD_QUEUE_HEAD_WAITING_FOR_A_FOCUS_ANSWER);
  out.blockerPostedMs = Date.now();
  await until("[...boxActiveTaskIds].includes(" + out.blocker + ")", "blocker in", 20000);
}
async function releaseQueueHead(out) {
  out.blockerBeforeDelete = await ev(BLOCKER_HELD(out.blocker));
  out.blockerHeldMs = Date.now() - out.blockerPostedMs;
  await ev('api("/api/tasks/"+' + out.blocker + ',{method:"DELETE"})');
}

const seedOffset = (o) => ev('(async()=>{const bs=new Set(),ns=frames.map(f=>f.n);' +
  'for(const g of [ns,...ns.map(n=>[n])]){await planFor(g);await ft("focusmapUse",focusMapHolderType);' +
  'for(const t of await ft("tasks",cur))if(t.bucket)bs.add(t.bucket)}' +
  'await api("/api/focusmap",{method:"PUT",body:[...bs].map(b=>focusMapHolderType+" "+b+" offset ' + o + ' 1 20261101\\n").join("")});' +
  'fm.ok=0;await mapBoot()})()');
async function jobQueue(out) {
  await previewEnd();
  await ev("keepSpoolsForTests=1");
  await ev("countdownMs=200");
  keepSweepsWaitingForTheirFocusAnswer();
  await pick(1);
  await key("Enter");
  await until('task && task.state === "running" && task.kind === "scan" && !document.getElementById("stop").disabled', "sweep running", 30000);
  out.stopOn = await ev(afterQueueTableSync('[document.getElementById("stop").disabled,stateOf(frame(1))]'));
  await ev('document.getElementById("stop").click()');
  await until(markIs(1, "retry"), "frame 1 to retry", 30000);
  out.stopped = await ev('[...stripTasksById.values()].filter(j=>j.kind==="scan").map(j=>[j.state,j.reason])');
  letFocusAnswersThrough();
  await seedOffset(-300);
  for (const n of [1, 2, 4, 5]) {
    await pick(n);
    await key("m");
    await until(scanHas('F(' + n + ').focus_probe===0'), n + " no probe");
  }
  await holdQueueHead(out);
  await pick(1);
  await key("Enter");
  await until('jobOf(1) && jobOf(1).state === "queued"', "1 queued", 20000);
  await until("sel === 2", "frame 2");
  await key("Enter");
  await until('jobOf(2) && jobOf(2).state === "queued"', "2 queued", 20000);
  await ev("countdownMs=1500");
  await pick(4);
  await key("Enter");
  await until("sel === 5", "frame 5");
  await key("Enter");
  await until('jobOf(5) && jobOf(5).state === "queued"', "4, 5 queued", 20000);
  out.queued = await ev(tasksNow);
  out.bodyQueued = await ev("jobOf(5).body");
  out.badges = await badges([1, 2, 4, 5]);
  out.labelsQueued = await labels();
  await ev("countdownMs=200");
  await pick(5);
  await key("Backspace");
  await until('jobOf(4) && jobOf(4).frames.join() === "4" && !jobOf(5)', "5 out", 20000);
  out.afterOut = await ev(tasksNow);
  out.badge5 = (await badges([5]))[0];
  await until(decIs(5, "pending"), "review kept");
  out.before = await ev(tasksNow + '.filter(x=>x[1]==="queued")');
  await reload();
  await until('typeof stripTasksById === "object" && drawnFrameMarks.length === 6 && [...stripTasksById.values()].filter(j=>j.kind==="scan"&&!j.closed).length === 3', "rebuilt", 30000);
  await ev("keepSpoolsForTests=1");
  await ev(COUNT_WORKER_CALLS);
  out.after = await ev(tasksNow + '.filter(x=>x[1]==="queued")');
  out.badgesAfter = await badges([1, 2, 4, 5]);
  out.jobLeft = await ev('document.getElementById("jobLeft").textContent');
  await until('!document.getElementById("clr").hidden', "clear shown");
  await ev('document.getElementById("clr").click()');
  await until(markIs(2, "retry"), "cleared", 20000);
  out.cleared = await badges([1, 2, 4]);
  out.labelsCleared = await labels();
  await ev("countdownMs=200");
  await pick(2);
  await key("Enter");
  await until('jobOf(2) && jobOf(2).state === "queued"', "2 again", 20000);
  await releaseQueueHead(out);
  await until('framesWithDngInLibrary.includes(2) && !jobOf(2)', "2 landed", 60000);
  await ev(WR_IDLE);
  out.landed = await ev("framesWithDngInLibrary.slice()");
  const ls = await ev(opfsLs(out.strip));
  out.opfs = ls.map(f => f.name);
  out.opfsWhole = ls.filter(f => f.end).map(f => f.name);
  out.scanEnd = await scanNow();
  out.ops = await ev(OPS);
}

const SHORT_DATA_STREAM_RETRIES = "RETRY.waitsMs=Array(10).fill(100)";
async function fail(out) {
  await previewEnd();
  await ev(SHORT_DATA_STREAM_RETRIES);
  await seedOffset(0);
  await ev("countdownMs=200");
  for (const n of [2, 3, 4, 5]) {
    await pick(n);
    await key("x");
  }
  await pick(1);
  await key("Enter");
  await until('/not written: /.test(document.getElementById("qsw").textContent)', "the lost window said", 90000);
  await ev(WR_IDLE);
  await sleep(500);
  out.bad = await ev('document.getElementById("qsw").textContent');
  out.landedFail = await ev("framesWithDngInLibrary.slice()");
  out.restarted = await ev('!document.getElementById("toast").hidden || !!cancelCountdown || [...stripTasksById.values()].filter(j=>j.kind==="scan").length > 1');
  out.name = await ev('[...stripTasksById.values()].find(j=>j.kind==="scan").name');
  out.tid = await ev('[...stripTasksById.values()].find(j=>j.kind==="scan").id');
  await until('/this computer fell behind the scanner/.test(document.getElementById("rst").textContent)', "the stopped scan said", 30000);
  await sleep(500);
  out.said = await ev('document.getElementById("rst").textContent');
  out.state = await ev('(async()=>(await api("/api/tasks")).tasks.filter(t=>t.kind==="scan").map(t=>[t.state,t.reason]))()');
  out.landed = await ev("framesWithDngInLibrary.slice()");
}

async function again(out) {
  await previewEnd();
  out.first = await ev('[...stripTasksById.values()].filter(j=>j.kind==="preview").map(j=>j.id)');
  holdNextStreamAtGate();
  await ev('document.getElementById("again").click()');
  await until('[...stripTasksById.values()].some(j=>j.kind==="preview"&&!j.closed&&j.id!==' + out.first[0] + ') || /error|exists/i.test(document.getElementById("rst").textContent)', "second preview", 30000);
  out.said = await ev('document.getElementById("rst").textContent');
  await until('liveBar.line > 0 && frames.length >= 1', "second stream", 30000);
  out.midOpen = await ev("!!pvOpen()");
  releaseGatedStream();
  await previewEnd();
  out.previews = await ev('get("/api/tasks").then(t=>JSON.parse(t).tasks.filter(x=>x.kind==="preview").map(x=>[x.id,x.name,x.state]))');
  out.nf = await ev("frames.length");
}

const SWEEP_WAITS_FOR_THE_ANSWER_HELD_AT_THE_PROXY = 'task && task.kind === "scan" && task.state === "waiting" && !!task.answering';
async function viewer(out) {
  await previewEnd();
  keepSweepsWaitingForTheirFocusAnswer();
  await ev("countdownMs=200");
  await pick(1);
  await key("Enter");
  await until(SWEEP_WAITS_FOR_THE_ANSWER_HELD_AT_THE_PROXY, "sweep waits for A's answer", 60000);
  const b = await newTabWithOwnSession();
  await cdp("Network.enable", {}, b);
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", b, false);
  await cdp("Page.navigate", { url: R().url + "#s=" + out.strip }, b);
  await until('typeof stripTasksById === "object" && !ctl() && document.querySelectorAll("#jobs tr").length > 1', "viewer", 30000, b);
  await until('/waiting/.test(document.getElementById("jobs").textContent)', "viewer's queue", 20000, b);
  out.viewerJobs = await ev('[...document.querySelectorAll("#jobs tr")].map(r=>[...r.cells].map(c=>c.textContent))', b);
  out.viewerSt = await ev('document.getElementById("rst").textContent', b);
  out.viewerTko = await ev('!document.getElementById("vw").hidden', b);
  out.viewerScan = await ev('(async()=>{try{await post("/api/tasks",{strip:cur,kind:"preview",name:"x",then:"home"});return "posted"}catch(e){return e.message}})()', b);
  await sleep(1500);
  out.viewerUrls = networkRequests.filter(e => e.sessionId === b && e.method === "Network.requestWillBeSent")
    .map(e => e.params.request.method + " " + new URL(e.params.request.url).pathname);
  await until("outReady()", "B's library open", 10000, b);
  await ev("window.confirm=()=>true", b);
  await ev('document.getElementById("tko").click()', b);
  await until('ctl() && typeof cur === "string" && cur === ' + JSON.stringify(out.strip), "B controls", 30000, b);
  await until("!ctl()", "A watches", 20000);
  await until('get("/api/tasks").then(t=>JSON.parse(t).tasks.some(x=>x.state==="stopped"))',
              "A's job ended", 20000, b);
  await until('/took over/.test(document.getElementById("rst").textContent)', "A says the take-over", 20000);
  out.aSt = await ev('document.getElementById("rst").textContent');
  out.aTko = await ev('!document.getElementById("vw").hidden');
  out.aTasks = await ev('get("/api/tasks").then(t=>JSON.parse(t).tasks.map(x=>[x.name,x.state,x.reason]))', b);
  await until('[...stripTasksById.values()].some(j=>j.kind==="scan"&&!j.closed&&j.frames.includes(1))', "queued again", 60000, b);
  out.requeued = await ev(tasksNow, b);
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent)).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})', b);
  letFocusAnswersThrough();
  try {
    await until('framesWithDngInLibrary.includes(1)', "B's frame written", 90000, b);
  } catch (e) {
    throw new Error(e.message + "\nB: " + (await ev('JSON.stringify([stSeen,[...stripTasksById.values()].map(j=>[j.id,j.name,j.srv,j.crops,j.sharp,!!j.body])])', b)));
  }
  await ev(WR_IDLE, b);
  out.bTasks = await ev(tasksNow, b);
  out.bScan = await scanNow(b);
  out.bFiles = await ev(LIB_NAMES, b);
  out.bLedger = await ev("ledgerOf(cur)", b);
  out.bBoot = await ev("lastQ.boot", b);
}

const barNow = `(()=>{const c=document.getElementById("live"),x=c.getContext("2d"),
  n=Math.min(liveBar.line||c.width,c.width),r={open:!!pvOpen(),n,w:c.width,h:c.height,
  pressed:invOn()?"true":"false"};
  if(!n)return r;const d=x.getImageData(0,0,n,c.height).data;let lit=0,sum=0;
  for(let i=0;i<d.length;i+=4){const v=d[i]+d[i+1]+d[i+2];sum+=v;if(v>30)lit++}
  Object.assign(r,{lit,px:n*c.height,sum});const f=frame(1);
  if(f){const q=Math.floor(f.w/4),m=(x0,w)=>{const a=x.getImageData(Math.round(x0),
    Math.round(f.y+12),Math.round(w),Math.round(f.h-24)).data;let s=0;
    for(let i=0;i<a.length;i+=4)s+=a[i]+a[i+1]+a[i+2];return s/(a.length/4)};
    r.dense=m(f.x+q/2,q/2);r.thin=m(f.x+f.w-q,q/2)}return r})()`;

const invOn = 'invOn()===1 && invShown()',
  invOff = 'invOn()===0 && !invShown()';
const ENGINE_REFUSES_STRIP_PRINTS = `(()=>{const p=W.postMessage;window.__refuseStrip=1;
W.postMessage=(m,t)=>{if(!__refuseStrip||m.op!=="stripPrint")return p(m,t);
(window.__refusedAtMs=window.__refusedAtMs||[]).push(Date.now());
setTimeout(()=>W.onmessage({data:{id:m.id,err:"strip: no preview rows"}}),0)}})()`;
const REFUSED_FOR_MS = 400;
async function live(out) {
  out.invDefault = await ev("invOn()");
  await ev("invToggle()");
  await until(invOff, "plain before the first look");
  out.during = await ev(barNow);
  out.invDuring = await ev('!invAvailable()');
  await ev(COUNT_WORKER_CALLS);
  await ev(ENGINE_REFUSES_STRIP_PRINTS);
  await ev("invReset(),drawStrip()");
  await sleep(REFUSED_FOR_MS);
  out.refusedWhileStreaming = await ev("({atMs:window.__refusedAtMs||[],reprintEveryMs:INV_REPRINT_EVERY_MS,isStillStreaming:!!pvOpen()})");
  await ev("__refuseStrip=0");
  await ev("invToggle()");
  await until(invOff + " && !inv.busy", "plain after the refusals");
  const lineAtFlip = await ev("liveBar.line");
  await ev("invToggle()");
  await until(invOn + ' && !inv.busy && (inv.key.endsWith("|end") || +inv.key.split("|").pop() >= ' + lineAtFlip + ')',
              "inverted from the flip on while streaming", 30000);
  out.invLive = await ev(barNow);
  out.liveRows = await ev("inv.key");
  await ev('invToggle()');
  await until(invOff, "plain while streaming");
  out.plainLive = await ev(barNow);
  await ev('invToggle()');
  releaseGatedStream();
  await previewEnd();
  out.feeds = await ev("[__ops.feeds||0,__ops.moved||0]");
  out.pvId = await ev('[...stripTasksById.values()].find(j=>j.kind==="preview").id');
  out.lines = await ev("streamedPreview.p ? +streamedPreview.p.kv.lines : 0");
  out.invAfter = await ev('!invAvailable()');
  await until(invOn + ' && inv.key.endsWith("|end")', "inverted at the end", 30000);
  out.stripPrints = await ev("__ops.stripPrint||0");
  out.inverted = await ev(barNow);
  await ev('invToggle()');
  await until(invOff, "plain again");
  out.plain = await ev(barNow);
  await ev('invToggle()');
  await until(invOn, "inverted again", 30000);
  await ev('invToggle()');
  await until(invOff, "plain once more");
  out.back = await ev(barNow);
  out.togglePrints = (await ev("__ops.stripPrint||0")) - out.stripPrints;
  await until("!scanDue && !scanWriting", "no save on its way that brings the old film back");
  await ev('(async()=>{openScan.emulsion="generic-bw";factsByScan.set(openScan,await scanRule("facts",{scan:openScan}));await ft("printEmulsion","generic-bw")})()');
  await ev('invToggle()');
  await until(invOn + ' && inv.key.includes("|generic-bw|")', "inverted, generic-bw", 30000);
  out.emulsionPrints = (await ev("__ops.stripPrint||0")) - out.stripPrints;
  await ev("filmCtrls()");
  const opts = (id) => '[...document.getElementById("' + id + '").options].map(o=>o.value)',
    pickOpt = (id, v) => '(()=>{const s=document.getElementById("' + id + '");s.value="' + v +
      '";s.dispatchEvent(new Event("change"))})()';
  out.films = await ev(opts("pfilm"));
  out.paperOff = await ev('document.getElementById("ppaper").disabled');
  const n0 = await ev("__ops.stripPrint||0");
  await ev(pickOpt("pfilm", "kodak-t-max-100"));
  await until(scanHas('s.emulsion==="kodak-t-max-100"'), "film saved");
  out.papers = await ev(opts("ppaper"));
  await ev(pickOpt("ppaper", "ilford-fb-grade-4"));
  await until(scanHas('s.emulsion==="kodak-t-max-100"&&s.paper==="ilford-fb-grade-4"'), "paper saved");
  await until(invOn + ' && inv.key.includes("|kodak-t-max-100+ilford-fb-grade-4|")',
              "inverted on the paper", 30000);
  out.paperPrints = (await ev("__ops.stripPrint||0")) - n0;
}

async function onlyFrame1() {
  await pick(1);
  await key("Enter");
  await until(decIs(1, "confirmed"), "frame 1 confirmed");
  for (const n of [2, 3, 4, 5]) {
    await pick(n);
    await key("x");
  }
  await ev("countdownMs=300");
  await ev("maybeStart()");
}
const keysNow = '[...document.querySelectorAll("#keys [data-slider^=cmyd] b")].map(b=>b.textContent).join()';
const bigSum = '(()=>{const c=document.getElementById("big"),d=c.getContext("2d").getImageData(0,0,c.width,c.height).data;let s=0;for(let i=0;i<d.length;i+=4)s+=d[i]+d[i+1]+d[i+2];return [c.width,c.height,s]})()';
async function sliders(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await pick(1);
  await until(IDLE, "idle");
  out.atRest = await slidersIn("keys");
  out.bigAtRest = await ev(bigSum);
  await dragSlider("keys", "Shadows", 0.5, 1);
  await until(IDLE, "shadows drawn");
  out.dragged = await slidersIn("keys");
  out.bigDragged = await ev(bigSum);
  out.focusAfterDrag = await ev("document.activeElement.tagName");
  await until(scanHas('F(1).tone.join(" ")==="0 100 0 0"'), "the tone saved");
  await pressRealKey("ArrowRight");
  await until("sel===2", "the arrow key picks the next frame");
  out.other = await slidersIn("keys");
  await pick(1);
  out.afterArrow = await slidersIn("keys");
  await doubleClickSlider("keys", "Shadows");
  await until(IDLE, "back at 0");
  out.doubleClicked = await slidersIn("keys");
  out.bigDoubleClicked = await ev(bigSum);
  await ev("(()=>{for(let i=0;i<34;i++)click(0,1)})()");
  await until(IDLE, "clicks past the end");
  out.beyond = await slidersIn("keys");
  await dragSlider("keys", "Cyan", 0.98, 0.75);
  await until(IDLE, "cyan moved");
  out.movedFromBeyond = await slidersIn("keys");
  await dragSlider("keys", "Whites", 0.5, 0);
  await ev('setFilm("printEmulsion","kodak-t-max-100")');
  await until(IDLE, "black and white");
  out.blackAndWhite = await slidersIn("keys");
  await ev("reset()");
  await until(scanHas('F(1).tone.join(" ")==="0 0 0 0"&&F(1).cmyd.join(" ")==="0 0 0 0"'), "reset saved");
  out.reset = await slidersIn("keys");
}
async function speed(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await ev(COUNT_WORKER_CALLS);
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
  await ev('document.getElementById("name").value="typing"');
  await ev(OPS0);
  await ev("countdownMs=300");
  await ev("maybeStart()");
  await until('framesWithDngInLibrary.includes(1) && framesWithDngInLibrary.includes(2) && ' +
              '[...stripTasksById.values()].filter(j=>j.kind==="scan").every(j=>j.closed)',
              "window landed", 180000);
  await ev(WR_IDLE);
  await until(IDLE, "idle after landing");
  out.land = await ev(OPS);
  out.nameKept = await ev('document.getElementById("name").value');
  await ev('document.getElementById("name").value=""');
  await until(IDLE, "idle");
  await ev(OPS0);
  out.clickKeys = await ev('(()=>{for(let i=0;i<5;i++)click(0,1);return ' + keysNow + '})()');
  await until(IDLE, "clicks rendered");
  out.clickOps = await ev(OPS);
  out.clickBig = await ev(bigSum);
  await ev("(async()=>{bigPrint=null;await drawBig()})()");
  out.singleBig = await ev(bigSum);
  await ev(OPS0);
  await ev("turn(90)");
  await until(IDLE, "turned");
  out.turnOps = await ev(OPS);
  await ev("turn(-90)");
  await ev("reset()");
  await until(IDLE, "reset");
  await pick(1);
  await until(IDLE, "idle");
  await ev(OPS0);
  await pick(2);
  await until(IDLE, "picked 2");
  out.pickOps = await ev(OPS);
  out.rowSame = await ev('(async()=>{const r=document.getElementById("jobs").rows[1];' +
    'await onQueue(await api("/api/tasks"));return document.getElementById("jobs").rows[1]===r})()');
  await ev('(()=>{const n=document.getElementById("name");n.value="cat";n.dispatchEvent(new Event("change"))})()');
  await until('document.getElementById("jobs").rows[2].cells[1].textContent==="cat"', "name in the row");
  await ev('(()=>{const n=document.getElementById("name");n.value="";n.dispatchEvent(new Event("change"))})()');
  out.liveSets = await ev(`(async()=>{const c=document.getElementById("live");let n=0;
    for(const p of ["width","height"]){const d=Object.getOwnPropertyDescriptor(HTMLCanvasElement.prototype,p);
    Object.defineProperty(c,p,{configurable:true,get(){return d.get.call(this)},set(v){n++;d.set.call(this,v)}})}
    for(const f of [3,4,5,3,4])await pick(f);
    delete c.width;delete c.height;return n})()`);
  out.ringed = await ev("drawnFrameMarks.filter(m=>m.on).map(m=>m.n)");
  await pick(2);
  await until(IDLE, "2");
  await pick(3);
  await until(IDLE, "3");
  await ev(OPS0);
  await pick(2);
  await until(IDLE, "2 again");
  out.cacheBack = await ev(OPS);
  await ev(OPS0);
  await ev("click(0,1)");
  await until(IDLE, "clicked");
  out.cacheClick = await ev(OPS);
  await ev(OPS0);
  await ev("click(0,-1)");
  await until(IDLE, "unclicked");
  out.cacheUnclick = await ev(OPS);
  await pick(2);
  await ev("click(1,1);click(1,1);turn(90)");
  await until(IDLE, "frame 2 set");
  const f2 = (k, r) => printIs(2, k, r);
  await until(f2("0 2 0 0", 90), "frame 2 saved");
  const f2Now = 'kOf(2).join()+"/"+turnOf(2)';
  const settle = () => quiet(500);
  await settle();
  await ev("sel===2||pick(2)");
  await until("sel===2&&" + IDLE, "frame 2 selected");
  await ev("printSync();click(0,1);turn(90)");
  await settle();
  out.pickFresh = [await ev(f2Now), await ev(f2("0 2 0 0", 90))];
  await ev('window.__pm=W.postMessage;W.postMessage=(m,t)=>__pm(m.op==="printState"?{...m,op:"refused"}:m,t)');
  await ev("printSync()");
  await until(IDLE, "the print's read refused");
  out.readFailSaid = await ev('[document.getElementById("rst").textContent,' +
                             'logLines.some(l=>/ engine: printState: /.test(l))]');
  await ev("click(0,1);turn(90)");
  await settle();
  out.readFail = [await ev("(2 in kk)||(2 in turns)||!!printEditGenerations.isPrintRead"), await ev(f2("0 2 0 0", 90))];
  await ev("W.postMessage=__pm");
  await ev("printSync()");
  await until("printEditGenerations.isPrintRead&&" + IDLE, "the print read");
  await pick(1);
  await ev('pick(2);ft("printText").then(()=>click(0,1))');
  await settle();
  out.pickHeld = await ev(f2Now);
  await ev(OPS0);
  await ev('resync(2,new Error("probe"));click(0,1);ft("printText").then(()=>turn(90))');
  await settle();
  out.resync = [await ev(f2Now), await ev(f2("2 2 0 0", 180))];
  out.resyncSeq = await ev('__seq.filter(s=>/^[<>](printGet|rotation|clicks|rotate)$/.test(s))');
  await ev('kk[2]=[9,9,9,9];resync(2,new Error("probe"));turn(90)');
  await settle();
  out.split = await ev(f2Now);
  await ev("window.__s=[kk,turns,printEditGenerations];readPrint(2);printEditGenerations={k:{},t:{}};kk={};turns={}");
  await until(IDLE, "old read answered");
  out.oldStrip = await ev("(2 in kk)||(2 in turns)");
  await ev("[kk,turns,printEditGenerations]=__s");
  await ev("reset();turn(90)");
  await settle();
  await pick(1);
  await until(IDLE, "idle");
  out.jump = await ev('(async()=>{const answered=[],ask=(op,...a)=>ft(op,...a).then(()=>answered.push(op));' +
    'await Promise.all([ask("stripPrint",800),ask("stripPrint",800),ask("previewPrint",3,200)]);return answered})()');
}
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
const editSettled = () => ev("lastEditStep");
async function framesMode(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  out.scanPx = await ev("pxOf(1)");
  const f1 = await ev("frame(1)");
  const f6 = await ev("frame(6)");
  const belowFilmGapPx = 8, bandHeightPx = 70, afterLastFrameGapPx = 12,
    bandWidthPx = 150;
  const y0 = Math.round(f1.y + f1.h + belowFilmGapPx), y1 = y0 + bandHeightPx;
  const x0 = Math.round(f6.x + f6.w + afterLastFrameGapPx), x1 = x0 + bandWidthPx;
  await dragLive(x0, y0, x1, y1);
  await until('frames.length === 7 && frame(7)', "frame 7 drawn");
  await editSettled();
  out.draw = { n: await ev("frame(7).n"), type: await ev("frame(7).type") };
  await dragLive(x1 + 30, y0, x1 + 50, y0 + 4);
  await until('/under the minimum/.test(document.getElementById("rst").textContent)', "small refused");
  out.draw.small = await ev('document.getElementById("rst").textContent');
  const saidOnTheStatusLineAndTheBed = '[document.getElementById("rst").textContent,document.getElementById("bigwhy").textContent]';
  out.draw.redrawFailsAfterRefusal = await ev("redraw().then(()=>" + saidOnTheStatusLineAndTheBed + ")");
  out.draw.cropOfUndrawableFrame = await ev('(async()=>{const f=frame(7),was=undo.up.length;st("");' +
    'await crop(f,{x:f.x,y:f.y,w:f.w-2,h:f.h});return [undo.up.length-was,...' + saidOnTheStatusLineAndTheBed + ']})()');
  out.draw.pickedWhileUndrawableFrameDraws = await ev('(async()=>{pick(7);await pick(1);' +
    'return [!!bigPrint,document.getElementById("bigwhy").textContent]})()');
  out.draw.noiseReductionRefusedOnce = await ev('(async()=>{const real=ft.t;bcClear();' +
    'ft.t=(op,moved,...a)=>{if(op!=="previewPrint"||a[0]!==1)return real(op,moved,...a);ft.t=real;return Promise.reject(engineRefusal(op,"probe"))};' +
    'st("kept");await redraw();const said=[!!bigPrint,...' + saidOnTheStatusLineAndTheBed + '];' +
    'pvNrErr.delete(1);await redraw();return [...said,document.getElementById("bigwhy").textContent]})()');
  await pick(7);
  const cut7 = await ev("frame(7).x + frame(7).w / 2 + 0.3141");
  await ev("splitCutPreviewPx=" + cut7);
  await key("c");
  await until('frames.length === 8 && frame(8)', "split by c");
  await editSettled();
  out.split = { n: 8, type: await ev("frame(8).type") };
  await ev("pick(7)");
  await key("v");
  await until("frames.length === 7", "merged by v");
  await editSettled();
  out.merge = await ev("frames.map(f=>f.n)");
  await ev('localStorage.setItem("keys","dvorak")');
  await ev("pick(7)");
  await ev("splitCutPreviewPx=" + cut7);
  await key("j");
  await until("frames.length === 8", "split by j");
  await editSettled();
  await key("k");
  await until("frames.length === 7", "merged by k");
  await editSettled();
  out.dvorak = await ev("frames.map(f=>f.n)");
  await ev('localStorage.setItem("keys","qwerty")');
  await pick(7);
  await ev("splitCutPreviewPx=" + cut7);
  await ev('document.getElementById("sp").click()');
  await until("frames.length === 8", "split by button");
  await editSettled();
  await ev('document.getElementById("mg").click()');
  await until("frames.length === 7", "merge by button");
  await editSettled();
  out.buttons = await ev("frames.map(f=>f.n)");
  await ev('window.undo0=frames.map(f=>[f.n,f.type,f.x]).join("|")');
  await ev('window.pk7=(t)=>(t.split("[frame 7]")[1]||"").split("[frame ")[0].includes("focus_probe = yes")');
  await ev("window.e0=undo.up[undo.up.length-1].text");
  await ev("frameSet(7, ppiOf(7), pk7(e0) ? 0 : 1)");
  await sleep(400);
  await ev('document.getElementById("un").click()');
  await until('frames.map(f=>[f.n,f.type,f.x]).join("|") !== undo0', "undone");
  await editSettled();
  out.undone = await ev("frames.map(f=>f.n)");
  out.undoProbe = await ev('(async()=>{const b=pk7;' +
    'const sc=await ' + SCAN_NOW + ';' +
    'return [b(e0),b(await probesNow(e0)),b(sc.job),b(await ft("jobText")),sc.frames.find(f=>f.n===7).focus_probe]})()');
  await ev('document.getElementById("rd").click()');
  await until('frames.map(f=>[f.n,f.type,f.x]).join("|") === undo0', "redone");
  await editSettled();
  out.redone = await ev("frames.map(f=>f.n)");
  await ev("frameSet(7, ppiOf(7), pk7(e0) ? 1 : 0)");
  await ev('window.n51=undo.up.length+undo.re.length');
  await ev("window.u0=undo.up[0]");
  await ev('(async()=>{for(let i=0;i<51;i++){const e=await undoSnap("crop",[1]);await undoPush(e)}})()');
  out.cap = await ev("undo.up.length + undo.re.length");
  out.capOldGone = await ev("!!u0 && !undo.up.includes(u0)");
  out.capWas = await ev("n51");
  await holdQueueHead(out);
  await ev("countdownMs=300");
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
  await pick(nn);
  await key("m");
  await until("frameProbeOverride[" + nn + "] === 0", "own frame no probe");
  await key("Enter");
  await until("dec[" + nn + "] === \"confirmed\"", "own frame confirmed");
  await releaseQueueHead(out);
  await until("jobOf(" + nn + ") && jobOf(" + nn + ").name !== task1", "own task", 120000);
  out.own = {
    one: q1,
    num: nn,
    frames: await ev("jobOf(" + nn + ").body.frames.slice()"),
    name1: await ev("task1"),
    name2: await ev("jobOf(" + nn + ").name"),
  };
  await until('[...stripTasksById.values()].every(j=>j.closed)', "own task landed", 120000);
  await ev(WR_IDLE);
  await ev("countdownMs=300");
  await pick(6);
  out.halfBefore = (await badges([6]))[0];
  await key("m");
  await until("frameProbeOverride[6] === 0", "6 no probe");
  await key("Enter");
  await until(decIs(6, "confirmed"), "6 confirmed");
  out.halfState = (await badges([6]))[0];
  await until("framesWithDngInLibrary.includes(6) && [...stripTasksById.values()].every(j=>j.closed)", "landed", 120000);
  out.halfTask = await ev('(()=>{const j=[...stripTasksById.values()].find(j=>j.kind==="scan"&&j.frames.includes(6));return j&&{frames:j.frames,body:j.body,state:j.state}})()');
  out.halfJob = await ev("openScan.job");
  await ev(WR_IDLE);
  out.halfJpeg = await fileB64("scans/" + out.folder + "/out/1_06.jpg");
  await ev(COUNTDOWN_NEVER_ENDS);
  await until('document.getElementById("un").disabled === false', "undo live");
  await scanNow();
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  out.reload = { frames: await ev("frames.map(f=>f.n)"), undo: await ev(stacks),
                 off: await ev('document.getElementById("un").disabled') };
}
const LOADED_WITH_A_FRAME_PICKED = 'frames.length && !pvOpen() && scanHasPageJob && sel';
const holdScan = (ms) => 'window.__fail=async n=>{if(/preview1\\.json$/.test(n))await new Promise(y=>setTimeout(y,' + ms + '))}';
const SLOW = holdScan(600),
  SCAN_SAVE_HELD_PAST_REVIEW = holdScan(3000),
  FAST = 'window.__fail=async()=>{}';
const framesNow = 'frames.map(f=>[f.n,f.type,f.x]).join("|")';
const stacks = 'undo.up.length+"/"+undo.re.length';
const STATE = '(async()=>{const s=await ' + SCAN_NOW + ';return [!!s&&s.job===openScan.job,undo.up.length]})()';
async function races(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  const f1 = await ev("frame(1)"), f6 = await ev("frame(6)");
  const y0 = Math.round(f1.y + f1.h + 8), y1 = y0 + 70;
  const x0 = Math.round(f6.x + f6.w + 12);
  out.s0 = await ev(framesNow);
  out.up0 = await ev("undo.up.length");
  await ev(SLOW);
  await ev(COUNT_API_CALLS);
  await dragLive(x0, y0, x0 + 70, y1);
  await dragLive(x0 + 90, y0, x0 + 160, y1);
  await until("frames.length === 8", "two drawn", 30000);
  await quiet();
  out.s2 = await ev(framesNow);
  out.adds = await ev('[undo.up.length,undo.up.length>1&&undo.up[undo.up.length-1].text!==undo.up[undo.up.length-2].text]');
  out.addState = await ev(STATE);
  await ev('act("undo-edit");act("undo-edit")');
  await quiet();
  out.undo2 = [await ev(framesNow), await ev(stacks)];
  await ev('act("redo-edit");act("redo-edit")');
  await quiet();
  out.redo2 = [await ev(framesNow), await ev(stacks)];
  out.redoState = await ev(STATE);
  await ev(FAST);
  await ev(COUNT_API_CALLS);
  await ev('window.__cur=cur');
  await ev('undoEdit(-1).then(()=>{cur="zz-undo"})');
  await quiet();
  out.other = await ev(SCAN_JSON);
  await ev("cur=__cur");
  out.ownState = await ev(STATE);
  out.own = await ev(stacks);
  await ev(SCAN_SAVE_HELD_PAST_REVIEW);
  await ev(COUNT_API_CALLS);
  await ev('window.__fu="";undoEdit(-1).then(()=>{__fu=' + framesNow + ';return review(cur)})');
  await quiet(700, 30000);
  await until(LOADED_WITH_A_FRAME_PICKED, "reviewed", 90000);
  await ev(FAST);
  await ev(COUNT_API_CALLS);
  out.flush = [await ev(framesNow + "===__fu&&__fu!==''"), await ev(stacks),
               await ev('document.getElementById("rst").textContent')];
}
const ctrlKey = (k) => ev('dispatchEvent(new KeyboardEvent("keydown",{key:' + JSON.stringify(k) + ',ctrlKey:true,shiftKey:' + (k === "Z") + '}))');
const errOf = (call) => ev('(async()=>{try{await ' + call + ';return "ok"}catch(e){return e.message}})()');
const rst = () => ev('document.getElementById("rst").textContent');
async function frames2Mode(out) {
  await until("pvOpen() && frame(1)", "frame 1 while streaming", 60000);
  out.open = {
    split: await errOf('ft("frameSplit",1,frame(1).x+frame(1).w/2,meta)'),
    merge: await errOf('ft("frameMerge",1,meta)'),
    add: await errOf('ft("frameAdd",[frame(1).x,frame(1).y+frame(1).h+8,150,70],meta)'),
    set: await errOf('ft("framesSet","[strip]\\nholder = 24x217\\n")'),
    still: await ev("!!pvOpen()"),
  };
  releaseGatedStream();
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  out.ctrl = await ev('["qwerty","dvorak"].map(p=>[KM.ctrl[p].z,KM.ctrl[p].Z])');
  await pick(3);
  await key("c");
  await until("frames.length === 7", "3 split");
  await editSettled();
  const made = await ev("Math.max(...frames.map(f=>f.n))");
  out.made = made;
  await pick(made);
  await ev("click(0,1);click(0,1)");
  await until("kOf(" + made + ")[0] === 2", "C+2");
  await ctrlKey("z");
  await until("frames.length === 6", "split undone");
  await editSettled();
  out.undoSel = await ev("[sel, !!frame(sel)]");
  await ev('localStorage.setItem("keys","dvorak")');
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
  await key("v");
  await until("frames.length === 6 && !frame(" + made + ")", "merged");
  await editSettled();
  out.mergeSel = await ev("sel");
  out.guard = await ev('(()=>{const s=sel;sel=' + made + ';click(0,1);reset();turn(90);const k=kk[' + made + '];sel=s;return k})()');
  out.merged = await scanNow();
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  await ev(COUNTDOWN_NEVER_ENDS);
  await ctrlKey("z");
  await until('/nothing to undo/.test(document.getElementById("rst").textContent)', "nothing to undo", 10000).catch(() => {});
  out.reloadUndo = { n: await ev("frames.map(f=>f.n)"), said: await rst(), stacks: await ev(stacks) };
  const n0 = await ev("frames.length");
  await pick(5);
  await key("c");
  await until("frames.length === " + (n0 + 1), "5 split after reload");
  await editSettled();
  const made5 = await ev("Math.max(...frames.map(f=>f.n))");
  await key("v");
  await until("frames.length === " + n0, "5 merged after reload");
  await editSettled();
  out.reloadEdits = { made: made5, n: await ev("frames.map(f=>f.n)") };
  await holdQueueHead(out);
  for (const n of await ev("frames.map(f=>f.n).filter(n=>n!==1)")) {
    await pick(n);
    await key("x");
  }
  await ev("countdownMs=300");
  await pick(1);
  await key("Enter");
  await until('jobOf(1) && jobOf(1).state === "queued"', "1 queued");
  await key("c");
  await until('/is in the job|queued/.test(document.getElementById("rst").textContent)', "queued split refused", 10000).catch(() => {});
  out.queuedSplit = [await rst(), await ev("frames.length")];
  await releaseQueueHead(out);
  await until("framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].every(j=>j.closed)", "1 landed", 120000);
  await ev(WR_IDLE);
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev('(async()=>{const t=openScan.job;const e=await undoSnap("crop",[1]);e.text=t.replace(/(\\[frame 1\\][^]*?window = )([\\d.]+)/,(m,a,b)=>a+(+b+0.5).toFixed(3));undo.up.push(e);e.started=[]})()');
  await ctrlKey("z");
  await until('/frame 1 is done since: undo would change it/.test(document.getElementById("rst").textContent)', "undo over 1 refused", 10000).catch(() => {});
  out.doneRefused = await rst();
  await ev("undo.up[undo.up.length-1].started=[1]");
  await ev('document.getElementById("rst").textContent=""');
  await ctrlKey("z");
  await until("rescan.has(1)", "undo over 1 allowed", 20000).catch(() => {});
  out.doneAllowed = [await rst(), await ev("rescan.has(1)")];
}
const share1 = '[...stripTasksById.values()].find(j=>j.kind==="scan")';
const SHARE_TASK_AS_BOOLEAN_NOT_ITS_DATA = "!!" + share1;
const SEED_IN_FOCUS_SCORE_MILLIONTHS = 170000;
async function mapCheck(out, near = 0) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  out.seed = await ev('(async()=>{await planFor([1]);await ft("focusmapUse",focusMapHolderType);' +
    'const t=(await ft("tasks",cur))[0];' +
    'await api("/api/focusmap",{method:"PUT",body:focusMapHolderType+" "+(t.bucket+' + near + ')+" peaks 0/20261101/3/0/0/' + SEED_IN_FOCUS_SCORE_MILLIONTHS + '\\n"});' +
    'ls("focusProbeBeforeScan","1");toggleSet(document.getElementById("probe"),true);' +
    'fm.ok=0;await mapBoot();return {bucket:t.bucket,step:t.step}})()');
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent+" |band "+(focusTakenWithHalfDof&&focusTakenWithHalfDof[2]))).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})');
  await ev("window.plotted=0;{const p0=plot;plot=()=>{plotted=!document.getElementById(\"fz\").hidden||1;p0()}}");
  await onlyFrame1();
  await until(SHARE_TASK_AS_BOOLEAN_NOT_ITS_DATA, "probe posted", 30000);
  out.body = await ev(share1 + ".body");
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].filter(j=>j.kind==="scan").every(j=>j.closed)',
              "window ended", 120000);
  await ev(WR_IDLE);
  out.more = await ev(share1 + ".more");
  out.found = await ev(share1 + ".found");
  out.scan = await ev(share1 + ".scan");
  await until('get("/api/focusmap").then(t=>/ peaks .*\\/(?!20261101)\\d{8}\\//.test(t))', "peaks stored", 30000);
  out.scanEnd = await scanNow();
  out.map = await ev('get("/api/focusmap")');
  out.fmw = await ev('document.getElementById("fmw").textContent');
  out.seen = await ev("stSeen");
  out.plot = await ev("!!plotted");
}
async function mapok(out) {
  await mapCheck(out);
  await reload();
  await until('typeof frames === "object" && frames.length >= 1 && !pvOpen() && fm.ok', "reloaded", 60000);
  out.again = await ev('(async()=>{await ft("focusmapUse",focusMapHolderType);await planFor([1]);' +
    'return (await ft("tasks",cur)).map(t=>[t.source,t.n,t.reference>0,t.frame])})()');
}
const mapsearch = (out) => mapCheck(out);
const mapnear = (out) => mapCheck(out, 50);
async function probeoff(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await onlyFrame1();
  await until(SHARE_TASK_AS_BOOLEAN_NOT_ITS_DATA, "window posted", 30000);
  out.body = await ev(share1 + ".body");
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].filter(j=>j.kind==="scan").every(j=>j.closed)',
              "window ended", 120000);
  out.map = await ev('get("/api/focusmap")');
  out.scanEnd = await scanNow();
}
async function edge(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await onlyFrame1();
  await until('/calibrate focus/.test(document.getElementById("fmw").textContent)',
              "calibration warning", 120000);
  out.fmw = await ev('document.getElementById("fmw").textContent');
  out.body = await ev(share1 + ".body");
  await until('[...stripTasksById.values()].filter(j=>j.kind==="scan").every(j=>j.closed)', "window ended", 60000);
  out.map = await ev('get("/api/focusmap")');
  out.state1 = await ev(afterQueueTableSync("stateOf(frame(1))"));
}

const LOOK = `(()=>{const q=s=>document.querySelector(s),bg=e=>e&&getComputedStyle(e).backgroundColor,
  hs=[...document.querySelectorAll("button")].filter(b=>b.offsetParent).map(b=>b.getBoundingClientRect().height);
  return {sw:document.documentElement.scrollWidth,iw:innerWidth,nav:q("nav").getBoundingClientRect().height,
  btn:Math.min(...hs),body:bg(document.body),bw:bg(q("#bw")),fst:bg(q("#fst")),
  state:q("#fst")&&q("#fst").textContent,sc:typeof FRAME_STATE_COLOURS==="object"?FRAME_STATE_COLOURS:null,
  pb:q("#pb")&&getComputedStyle(q("#pb")).animationName,
  kbd:[...document.querySelectorAll("#keys kbd,.acts kbd")].map(k=>k.textContent).join(),
  big:q("#big")&&q("#big").getBoundingClientRect().height,bwh:q("#bw")&&q("#bw").clientHeight}})()`;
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
  await until('document.getElementById("em").options.length > 0', "landing");
  await lookAt(out, "landing");
  await scan(out);
  await previewEnd();
  await lookAt(out, "review");
  await cdp("Emulation.setEmulatedMedia", { features: [{ name: "prefers-reduced-motion", value: "reduce" }] }, R().sid);
  out.reduced = await ev('getComputedStyle(document.getElementById("pb")).animationName');
}

const QSW = 'document.getElementById("qsw").textContent';
async function folder(out) {
  await previewEnd();
  await ev('SD.spoolCapBytesOrNull=64<<10;window.__spool=[];window.__qsw=[];SD.onspool=td=>{__spool.push([td.spool.b,td.spool.full]);wrShow()};' +
    'new MutationObserver(()=>__qsw.push(document.getElementById("qsw").textContent)).observe(document.getElementById("qsw"),{childList:true,characterData:true,subtree:true})');
  await onlyFrame1();
  await until('/^frame \\d+ saved/.test(' + QSW + ')', "live written", 60000);
  releaseGatedStream();
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].every(j=>j.closed)', "landed", 120000);
  await ev(WR_IDLE);
  await quiet();
  out.scan = await scanNow();
  out.live = { said: await ev(QSW), files: await ev(LIB_LS()),
               calls: await ev("window.__calls"), closed: await ev("window.__closed"),
               aborts: await ev("window.__aborts") };
  const at = "scans/" + out.folder + "/";
  out.liveJpeg = await fileB64(at + "out/1_01.jpg");
  out.liveThumb = await fileB64(at + "out/thumbs/1_01.jpg");
  out.liveDng = await fileB64(at + "raw/1_01.dng");
  out.preview = await fileB64(at + "raw/preview1.dng");
  out.task = await ev('(()=>{const j=[...stripTasksById.values()].find(j=>j.kind==="scan");return {id:j.id,' +
    'boot:lastQ.boot||0,offset:focusTakenWithHalfDof&&focusTakenWithHalfDof[0],sweep:j.body.focus.sweep.concat(j.more||[]),ppi:j.body.window.ppi,bin:j.body.window.bin}})()');
  out.versions = { libft: await ev('ft("version")'), sancho: await ev('api("/api/status").then(j=>j.version)') };
  const win = await ev('[...stripTasksById.values()].find(j=>j.kind==="scan").name');
  await until(opfsLs(out.strip) + '.then(r=>!r.some(f=>f.name.startsWith(' + JSON.stringify(win + "@") + ')))', "spool removed", 30000).catch(() => {});
  out.spool = { keep: await ev('[...stripTasksById.values()].filter(j=>j.kind==="scan").map(j=>j.td && j.td.options.keep)'),
                said: await ev("__spool"), qsw: await ev("__qsw"), win,
                opfs: (await ev(opfsLs(out.strip))).map(f => f.name) };
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden', "landing", 30000);
  await ev('(()=>{Object.defineProperty(window,"showDirectoryPicker",{value:undefined,writable:true,configurable:true})})()');
  await ev("outSession()");
  await until('document.getElementById("scan").disabled && /browser is not supported/.test(document.getElementById("oq-say").textContent)', "no api said", 10000);
  out.noapi = { said: await ev('document.getElementById("oq-say").textContent'),
                disabled: await ev('document.getElementById("scan").disabled') };
}

const SAY = 'document.getElementById("oq-say").textContent',
  PATH = 'document.getElementById("oq-path").textContent';
const CARD = `({path:${PATH},say:${SAY},err:document.getElementById("oq-say").classList.contains("err"),
  off:document.getElementById("scan").disabled,choose:!document.getElementById("oq-choose").hidden,
  create:!document.getElementById("oq-create").hidden,allow:!document.getElementById("oq-allow").hidden})`;
const MKLIB = (name, file, text) => `(async()=>{const d=await (await navigator.storage.getDirectory())
  .getDirectoryHandle(${JSON.stringify(name)},{create:true});const w=await (await d.getFileHandle(
  ${JSON.stringify(file)},{create:true})).createWritable();await w.write(${JSON.stringify(text)});await w.close()})()`;
async function outrows(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  out.none = await ev(CARD);
  await ev('void Object.defineProperty(window,"showDirectoryPicker",{value:async()=>{throw new DOMException("x","AbortError")},writable:true,configurable:true})');
  await ev('document.getElementById("oq-choose").click()');
  await until('/cancelled/.test(' + SAY + ')', "cancel", 10000);
  out.cancel = Object.assign(await ev(CARD), { kept: await ev("libGet().then(h=>!!h)") });
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "");
  await ev('document.getElementById("oq-choose").click()');
  await until('!document.getElementById("oq-create").hidden', "not a library", 10000);
  out.empty = Object.assign(await ev(CARD), { picked: await ev("window.__picked"),
                                              files: await ev(LIB_LS()) });
  await ev('document.getElementById("oq-create").click()');
  await until("outReady()", "created", 10000);
  out.made = Object.assign(await ev(CARD), { files: await ev(LIB_LS()), calls: await ev("window.__calls"),
    scans: await ev('navigator.storage.getDirectory().then(r=>r.getDirectoryHandle("lib")).then(d=>d.getDirectoryHandle("scans")).then(()=>true,()=>false)') });
  await ev('window.__pick="lib2"');
  await ev('document.getElementById("oq-choose").click()');
  await until(PATH + '==="lib2"&&/not a library yet/.test(' + SAY + ')', "repick", 10000);
  out.repick = Object.assign(await ev(CARD), { picked: await ev("window.__picked") });
  await ev('navigator.storage.getDirectory().then(r=>r.removeEntry("lib2",{recursive:true}))');
  await ev("outSession()");
  await until('/gone/.test(' + SAY + ')', "gone", 10000);
  out.gone = await ev(CARD);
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
  await ev('window.__pick="lib"');
  await ev('document.getElementById("oq-choose").click()');
  await until("outReady()", "the library again", 10000);
  out.back = Object.assign(await ev(CARD), {
    db: await ev(`libDB().then(db=>new Promise(y=>{const q=db.transaction("folders").objectStore("folders").getAllKeys();q.onsuccess=()=>y(q.result)}))`),
    same: await ev('Promise.all([libGet(),navigator.storage.getDirectory().then(r=>r.getDirectoryHandle("lib"))]).then(([a,b])=>a.isSameEntry(b))') });
  const t2 = await newTabWithOwnSession();
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("prompt", "denied", "", t2, false);
  await cdp("Page.navigate", { url: R().url }, t2);
  await until('/Allow access/.test(' + SAY + ')', "new tab asks", 30000, t2);
  await until('typeof ctl === "function" && !ctl()', "new tab viewer", 10000, t2);
  out.tab = await ev(CARD, t2);
  await ev('document.getElementById("oq-allow").click()', t2);
  await until('/refused/.test(' + SAY + ')', "refused", 10000, t2);
  out.refused = await ev(CARD, t2);
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("prompt", "granted", "", t2);
  await ev('document.getElementById("oq-allow").click()', t2);
  await until("outReady()", "allowed", 10000, t2);
  out.allowed = Object.assign(await ev(CARD, t2), { requested: await ev("window.__requested", t2) });
  await ev('(()=>{Object.defineProperty(window,"showDirectoryPicker",{value:undefined,writable:true,configurable:true})})()');
  await ev("outSession()");
  await until('/browser is not supported/.test(' + SAY + ')', "no folder API said", 10000);
  out.noDir = Object.assign(await ev(CARD),
                            { sheet: await ev('typeof canShareFiles + "/" + typeof sheetCache') });
}

async function qsswitch(out) {
  await previewEnd();
  await ev(`(()=>{const pm=W.postMessage.bind(W);window.__jb=null;window.__held=0;
    W.postMessage=(m,t)=>{if(m&&m.op==="dngBegin"&&!window.__jb){window.__jb=m.a;window.__held=1;
    window.__go=()=>pm(m,t);return}return pm(m,t)}})()`);
  await onlyFrame1();
  await until("window.__held", "dngBegin held", 120000);
  const s = out.strip;
  await ev('location.hash="#s=zz_other"');
  await until('cur === "zz_other" && writersByWindowTask.size === 0', "other strip", 30000);
  releaseGatedStream();
  await ev("window.__go()");
  await sleep(1500);
  out.away = { files: await ev(LIB_LS()), aborts: await ev("window.__aborts"),
               said: await ev('(document.getElementById("qsw")||{}).textContent||""') };
  await ev('location.hash="#s=' + s + '"');
  await until('cur === ' + JSON.stringify(s) + ' && pvOk && !streamedPreview.live', "back", 90000);
  out.probe = await ev(`(async()=>{try{const r=await ft("dngBegin",...window.__jb);
    await ft("dngAbort",r.handle);return "ok"}catch(e){return String(e.message||e)}})()`);
  out.files = await ev(LIB_NAMES);
}

async function livestop(out) {
  await previewEnd();
  await onlyFrame1();
  const base = "scans/" + out.folder + "/";
  await until('/saving [1-9]\\d* %/.test(document.getElementById("qsw").textContent)', "live writing", 120000);
  out.mid = { said: await ev('document.getElementById("qsw").textContent'),
              files: await ev(LIB_LS()), calls: await ev("window.__calls") };
  await ev('document.getElementById("stop").click()');
  releaseGatedStream();
  await until('/nothing kept/.test(document.getElementById("qsw").textContent)', "live aborted", 60000);
  await until('[...stripTasksById.values()].every(j=>j.closed)', "stopped", 60000);
  out.scan = await scanNow();
  out.stopped = { said: await ev('document.getElementById("qsw").textContent'),
                  files: await ev(LIB_LS()), aborts: await ev("window.__aborts"),
                  tasks: await ev(tasksNow), base };
}

const SPOOLS = 'window.__spool=[];SD.onspool=td=>{__spool.push([td.spool.b,td.spool.full]);wrShow()}';
const FRAME_6_IS_WRITTEN_ONCE_ITS_SCAN_FAILED = 'window.__frame6Failed=new Promise(y=>window.__letFrame6BeWritten=y)';
async function stuckfolder(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted",
    "await new Promise(y=>setTimeout(y,300));if(/_06\\.dng$/.test(n))await window.__frame6Failed");
  await ev(SPOOLS);
  await previewEnd();
  await onlyFrame1();
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].every(j=>j.closed)', "frame 1 written", 240000);
  await ev(WR_IDLE);
  out.spool1 = await ev("__spool.splice(0)");
  await ev("SD.spoolCapBytesOrNull=64<<10");
  await ev(FRAME_6_IS_WRITTEN_ONCE_ITS_SCAN_FAILED + ";0");
  await pick(6);
  await key("Enter");
  await until('[...stripTasksById.values()].some(j=>j.kind==="scan"&&j.srv==="failed")', "frame 6 failed", 120000);
  await ev("__letFrame6BeWritten()");
  await until('[...stripTasksById.values()].filter(j=>j.kind==="scan").length === 2 && [...stripTasksById.values()].every(j=>j.closed)', "frame 6 window ended", 120000);
  await ev(WR_IDLE);
  out.spool6 = await ev("__spool.splice(0)");
  await until('/frame 6: .*: nothing kept$/.test(' + QSW + ')', "frame 6 said", 30000);
  out.said = await ev(QSW);
  out.retry = await ev("[...framesToRetry]");
  out.landed = await ev("framesWithDngInLibrary.slice()");
  await scanNow();
  out.sizes = await ev(LIB_LS() + ".then(r=>Object.fromEntries(Object.entries(r).map(([n,f])=>[n,f.size])))");
  out.files = Object.keys(out.sizes);
}
const BLOCKS_ITS_MAIN_THREAD_FOR_MS = 8000;
async function blocksitself(out) {
  await previewEnd();
  await ev("SD.spoolCapBytesOrNull=64<<10;SD.onspool=()=>{SD.onspool=wrShow;const from=performance.now();" +
    "while(performance.now()-from<" + BLOCKS_ITS_MAIN_THREAD_FOR_MS + ");window.__blockedForMs=performance.now()-from}");
  await onlyFrame1();
  await until('window.__blockedForMs&&[...stripTasksById.values()].some(j=>j.kind==="scan")&&[...stripTasksById.values()].every(j=>j.closed)', "frame 1 window ended", 120000);
  out.tasks = await ev(tasksNow);
}
async function short(out) {
  await previewEnd();
  await onlyFrame1();
  const shares = '[...stripTasksById.values()].filter(j=>j.kind==="scan")';
  await until(shares + '.length && ' + shares + '.every(j=>j.closed)', "window ended", 180000);
  await ev(WR_IDLE);
  out.win = await ev(shares + '[0].name');
  out.state = await ev(shares + '[0].srv');
  await until(opfsLs(out.strip) + '.then(r=>!r.some(f=>f.name.startsWith(' + JSON.stringify(out.win + "@") + ')))', "spool removed", 10000).catch(() => {});
  out.opfs = (await ev(opfsLs(out.strip))).map(f => f.name);
  out.scan = await scanNow();
  out.files = await ev(LIB_NAMES);
  out.said = await ev(QSW);
  out.landed = await ev("framesWithDngInLibrary.slice()");
}
async function orient(out) {
  await previewEnd();
  const shownTurns = 'JSON.stringify(Object.fromEntries(frames.map((f) => [f.n, turnOf(f.n)])))';
  await until(scanHas("s.frames.length === 6 && s.frames.every((f) => f.rotate === turnOf(f.n))"), "rotations saved", 30000);
  out.shown = JSON.parse(await ev(shownTurns));
  out.status = await ev('document.getElementById("rst").textContent');
  out.scan = await scanNow();
}
async function broken(out) {
  await previewEnd();
  await onlyFrame1();
  await until('[...stripTasksById.values()].some(j=>j.kind==="scan") && [...stripTasksById.values()].every(j=>j.closed)', "frame 1 window ended", 120000);
  await ev(WR_IDLE);
  await until('/frame 1: .*: nothing kept$/.test(' + QSW + ')', "frame 1 said", 30000);
  out.said = await ev(QSW);
  out.status = await ev('document.getElementById("rst").textContent');
  out.retry = await ev("[...framesToRetry]");
  out.landed = await ev("framesWithDngInLibrary.slice()");
  out.tasks = await ev(tasksNow);
}
const KEEP_WHEN_EACH_TASK_RAN = '(()=>{window.ranAtMs={};const apply=qApply;qApply=(q,acts)=>{' +
  'for(const t of q.tasks||[])if(t.state==="running"&&!(t.id in ranAtMs))ranAtMs[t.id]=Date.now();return apply(q,acts)}})()';
async function scanFrames1And6() {
  await ev(COUNTDOWN_NEVER_ENDS);
  for (const n of [1, 6]) {
    await pick(n);
    await key("Enter");
    await until(decIs(n, "confirmed"), "frame " + n + " confirmed");
  }
  for (const n of [2, 3, 4, 5]) {
    await pick(n);
    await key("x");
  }
  await ev("countdownMs=300");
  await ev("maybeStart()");
}
async function cutnext(out) {
  await previewEnd();
  await ev(KEEP_WHEN_EACH_TASK_RAN);
  await scanFrames1And6();
  await until('[1,6].every(n=>framesWithDngInLibrary.includes(n)) && [...stripTasksById.values()].filter(j=>j.kind==="scan").length === 2 && [...stripTasksById.values()].every(j=>j.closed)', "frames 1 and 6 written", 120000);
  await ev(WR_IDLE);
  out.ranAtMs = await ev("ranAtMs");
  out.tasks = await ev(tasksNow);
  out.landed = await ev("framesWithDngInLibrary.slice()");
  out.said = await ev(QSW);
}
const RETRIES_THAT_MEET_THE_NEXT_TASK_BEFORE_ITS_SCANNER_GIVES_UP = "RETRY.waitsMs=Array(40).fill(250)";
async function goneunseen(out) {
  await previewEnd();
  await ev(RETRIES_THAT_MEET_THE_NEXT_TASK_BEFORE_ITS_SCANNER_GIVES_UP);
  await scanFrames1And6();
  await until('[...stripTasksById.values()].filter(j=>j.kind==="scan").length === 2 && [...stripTasksById.values()].every(j=>j.closed)', "both windows ended", 120000);
  await ev(WR_IDLE);
  await until('/frame 1: /.test(' + QSW + ')', "frame 1 said", 30000);
  out.said = await ev(QSW);
  out.tasks = await ev(tasksNow);
}
const EVENT_STREAM_BACKS_OFF_PAST_THE_30_S_BOUND =
  'RETRY.waitsMs=Array(40).fill(60000);eventStream.close();eventStream.onerror();fetch("/_proxy/events-backing-off")';
const THE_PAGE_SAYS_WHY_BEFORE_ITS_30_S_BOUND_MS = 25000;
async function gonebackoff(out) {
  await previewEnd();
  await ev(RETRIES_THAT_MEET_THE_NEXT_TASK_BEFORE_ITS_SCANNER_GIVES_UP);
  await scanFrames1And6();
  await until('[...stripTasksById.values()].some(j=>j.kind==="scan"&&j.td&&j.td.retry)', "frame 1 retries its data", 120000);
  await ev(EVENT_STREAM_BACKS_OFF_PAST_THE_30_S_BOUND);
  await until('/frame 1: /.test(' + QSW + ')', "frame 1 said", THE_PAGE_SAYS_WHY_BEFORE_ITS_30_S_BOUND_MS);
  out.said = await ev(QSW);
  out.tasks = await ev(tasksNow);
}
const KEEP_EACH_WRITER_STATUS = 'window.qswSeen=[];setInterval(()=>{const q=document.getElementById("qsw"),t=q&&q.textContent;if(t&&qswSeen[qswSeen.length-1]!==t)qswSeen.push(t)},20)';
const KEEP_EACH_STATUS = '(()=>{window.stSeen=[];const said=st;st=(m,err)=>(stSeen.push(m),said(m,err))})()';
const writing = (n) => '/frame ' + n + ': saving [1-9]\\d* %/.test(' + QSW + ')';
const STRIP_PRINT = '(async()=>{const d=await ft("stripPrint",300);let t="";for(const v of d.rgba)t+=String.fromCharCode(v);' +
  'return {size:[d.w,d.h,d.rows],rgba:btoa(t)}})()';
async function recover(out) {
  await previewEnd();
  out.stripAtTheScan = await ev(STRIP_PRINT);
  await onlyFrame1();
  await until(writing(1), "frame 1 writing", 120000);
  releaseGatedStream();
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].every(j=>j.closed)', "frame 1 written", 120000);
  holdNextStreamAtGate();
  await pick(6);
  await key("Enter");
  await until(writing(6), "frame 6 writing", 120000);
  out.before = { tasks: await ev(tasksNow), job: await ev("openScan.job") };
  await reload(R().sid, "prompt");
  await ev(KEEP_EACH_WRITER_STATUS);
  await ev(KEEP_EACH_STATUS);
  releaseGatedStream();
  await until('!document.getElementById("alw").hidden', "the folder asked", 30000);
  await sleep(1500);
  out.asked = await ev("[window.__writes, Object.keys(window.__calls).length, window.__requested]");
  out.askedFiles = await ev(LIB_NAMES);
  await ev('document.getElementById("alw").click()');
  await until('typeof framesWithDngInLibrary === "object" && framesWithDngInLibrary.includes(6) && [...stripTasksById.values()].some(j=>j.kind==="scan") && [...stripTasksById.values()].every(j=>j.closed)', "frame 6 written after the reload", 120000);
  await ev(WR_IDLE);
  await scanNow();
  await until("qswSeen[qswSeen.length - 1] === " + QSW, "the writer status sampled", 5000);
  out.qswSeen = await ev("qswSeen");
  out.stSeen = await ev("stSeen");
  out.after = { tasks: await ev(tasksNow), files: await ev(LIB_NAMES),
                ledger: await ev('api("/api/ledger")'),
                calls: await ev("Object.keys(window.__calls).sort()"),
                landed: await ev("framesWithDngInLibrary.slice()"), requested: await ev("window.__requested"),
                alw: await ev('document.getElementById("alw").hidden') };
  await ev(COUNTDOWN_NEVER_ENDS);
  await pick(3);
  await key("Enter");
  await until(decIs(3, "confirmed"), "frame 3 confirmed");
  for (const n of [4, 5]) {
    await pick(n);
    await key("Enter");
    await until(decIs(n, "confirmed"), "frame " + n + " confirmed");
  }
  const raw = (n) => '{op:"raw",n:' + n + ',base:"0' + n + '",bytes:1,sha256:"0".repeat(64),task:999,boot:0}';
  await ev('(async()=>{scanChange(' + raw(4) + ');scanChange({op:"failed",n:4,why:"test"});' +
           'await scanChange(' + raw(5) + ');scanSave()})()');
  await scanNow();
  await ev('SD.remove(cur,"strip")');
  await until(opfsLs(out.strip) + '.then(r=>!r.some(f=>f.name.startsWith("strip@")))', "preview spool removed", 10000);
  await reload();
  await until('typeof streamedPreview === "object" && !!streamedPreview.keep', "preview for the screen", 30000);
  await until('framesWithDngInLibrary.includes(3) && [...stripTasksById.values()].some(j=>j.kind==="scan") && [...stripTasksById.values()].every(j=>j.closed)', "frame 3 written", 180000);
  await ev(WR_IDLE);
  await scanNow();
  out.again = { files: await ev(LIB_NAMES), calls: await ev("Object.keys(window.__calls).sort()"),
                landed: await ev("framesWithDngInLibrary.slice()"),
                job: await ev("openScan.job"), tasks: await ev(tasksNow),
                previews: await ev('api("/api/tasks").then(q=>q.tasks.filter(x=>x.kind==="preview").map(x=>[x.id,x.state]))'),
                nf: await ev("frames.length"), strip: await ev(STRIP_PRINT),
                st45: await ev(afterQueueTableSync("[4,5].map(n=>stateOf(frames.find(f=>f.n===n)))")),
                q45: await ev("[4,5].map(n=>!!jobOf(n))"),
                jpg1: await fileB64("scans/" + out.folder + "/out/1_01.jpg"),
                jpg3: await fileB64("scans/" + out.folder + "/out/1_03.jpg") };
}

const inPage = (fn, ...args) => ev("(" + fn.toString() + ")(..." + JSON.stringify(args) + ")");
const NN2 = (n) => String(n).padStart(2, "0");
const V10_FRAME = (n, o = {}) => Object.assign({
  n, decision: "confirmed", ppi: null, focus_probe: null, fastest: false, hdr: false, name: "",
  cmyd: [0, 0, 0, 0], tone: [0, 0, 0, 0],
  rotate: 0, dust: false, detail: { nr_sensor: 0, nr_chroma: 0 }, focus: null,
  raw: null, failed: null, out: null, earlier: [] }, o);
const V10_RAW = (n, bytes) => ({ file: "raw/" + NN2(n) + ".dng", bytes, sha256: "ab".repeat(32),
                                task: 7, boot: 1, columns: null, rows: null });
const V10_OUT = (n) => ({ file: "out/" + NN2(n) + ".jpg", thumb: "out/thumbs/" + NN2(n) + ".jpg",
                         libft: "1.0.0-alpha1", emulsion: "portra400", paper: "", cmyd: [0, 0, 0, 0], tone: [0, 0, 0, 0],
                         rotate: 0, dust: false,
                         detail: { nr_sensor: 1, nr_chroma: 2 } });
const V10_SCAN = (frames, o = {}) => Object.assign({
  schema: 10, created: "2026-11-26T10:00:00",
  versions: { libft: "1.0.0-alpha1", sancho: "1.0.0-alpha1" },
  holder: { choice: "auto", type: "24x217", code: "0A1F", note: "" }, ppi: 1730, jpeg: true,
  emulsion: "portra400", paper: "", proxy: null, detected: null, job: null, focus: null,
  frames }, o);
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
async function library(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  const s1 = V10_SCAN([
    V10_FRAME(1, { raw: V10_RAW(1, 10), out: V10_OUT(1) }),
    V10_FRAME(2, { raw: V10_RAW(2, 10) }),
    V10_FRAME(3, { raw: V10_RAW(3, 10) }),
    V10_FRAME(4, { raw: V10_RAW(4, 10), out: V10_OUT(4) }),
    V10_FRAME(5, { raw: V10_RAW(5, 10), out: V10_OUT(5) }),
    V10_FRAME(6, { raw: V10_RAW(6, 10), out: V10_OUT(6) }),
    V10_FRAME(7, { decision: "pending" }),
  ], { proxy: "raw/strip.dng" });
  const one = V10_SCAN([V10_FRAME(1, { raw: V10_RAW(1, 4) })]);
  const lib1 = '{"format": "flextight-library", "schema": 1}\n';
  await inPage(async (s1, one, lib1) => {
    const P = __kit.put, J = (o) => JSON.stringify(o, null, 2);
    await P("t/library.json", lib1);
    await P("t/notes.txt", "mine");
    await P("t/Photos/a.jpg", 7);
    await P("t/.DS_Store", 3);
    await P("t/library.json.crswap", 2);
    await P("t/scans/stray.txt", "not a scan");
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
    await P(a + "raw/extra.dng", 10);
    await P(a + "out/stray.jpg", 5);
    await P(a + "out/thumbs/stray.jpg", 3);
    await P(a + "notes.txt", "about this scan");
    await P(a + "old/x.dng", 10);
    await P(a + "raw/01.dng.crswap", 4);
    await P("t/scans/renamed by hand/scan.json", J(one));
    await P("t/scans/renamed by hand/raw/01.dng", 4);
    await P("t/scans/2026-11-26_005/scan.json", J(one));
    await __kit.rm("t/scans/2026-11-26_005");
    await P("t/scans/2026-11-25_010/raw/01.dng", 4);
    await P("t/scans/2026-11-26_002/scan.json", "{not json");
    await P("t/scans/2026-11-26_003/scan.json", J(Object.assign({}, one, { rating: 5 })));
    await P("t/scans/2026-11-26_004/scan.json", J(Object.assign({}, one, { ppi: "high" })));
    await P("t/scans/2026-11-26_006/scan.json", J({ schema: 11, anything: [1] }));
    await P("t/scans/2026-11-26_008/scan.json", J(Object.assign({}, one, { schema: 0 })));
    window.__calls = {};
  }, s1, one, lib1);
  out.before = await inPage(() => __kit.texts("t"));
  out.open = await inPage(async () => libOpen(await __kit.dirAt("t")));
  out.scans = await inPage(async () => {
    const listing = await libScans(await __kit.dirAt("t"));
    return { unknown: listing.unknown, scans: listing.scans.flatMap((s) => s.previews) };
  });
  out.after = await inPage(() => __kit.texts("t"));
  out.calls = await ev("window.__calls");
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
  out.create = await inPage(async () => {
    window.__calls = {};
    await libCreateOnClick();
    const r = { state: lib.state, texts: await __kit.texts("e"), dirs: await __kit.dirs("e"),
                calls: { ...window.__calls } };
    r.again = await libCreateOnClick().then(() => "made", (e) => e.message);
    lib.dir = await __kit.dirAt("n");
    await libRefresh();
    r.newer = await libCreateOnClick().then(() => "made", (e) => e.message);
    r.newerText = (await __kit.texts("n"))["library.json"];
    await __kit.put("fc/scans", "a file");
    lib.dir = await __kit.dirAt("fc");
    await libRefresh();
    r.failedCreate = await libCreateOnClick().then(() => "made", () => "failed");
    r.failedCreateFiles = Object.keys(await __kit.texts("fc"));
    const raw = await __kit.dirAt("q6/raw"), save = scanSave,
      olderDngGone = () => Promise.resolve({ gone: ["raw/01.dng"] });
    await __kit.put("q6/raw/01.dng", 4);
    scanSave = async () => false;
    await deleteTheOlderFilesOnceScanJsonNamesTheNew({ raw }, olderDngGone());
    r.olderDngAfterAFailedSave = Object.keys(await __kit.texts("q6/raw"));
    scanSave = async () => true;
    await deleteTheOlderFilesOnceScanJsonNamesTheNew({ raw }, olderDngGone());
    r.olderDngAfterASave = Object.keys(await __kit.texts("q6/raw"));
    scanSave = save;
    return r;
  });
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
    r.focus = await c((o) => (o.frames[0].focus = { offset: -12, scale: 1.5, source: "probe",
                                              ccd: 300000, lens: 600000, expected: 0, peak: -12.4,
                                              top: 0.2, crops: [[-20, 0.1], [0, 0.2], [20, 0.15]],
                                              check: 0.97 }));
    r.source = await c((o) => (o.frames[0].focus = { offset: 0, scale: 1, source: "guess",
                                               ccd: null, lens: null, expected: null, peak: null,
                                               top: null, crops: [], check: null }));
    const v8Print = (o) => {
      const { emulsion, paper, tone, ...rest } = o;
      return Object.assign({}, rest, { stock: emulsion, look: paper });
    };
    const v8Detail = (d) => Object.assign({}, d, { nr_grain: 0, sharpen: 0 });
    const s1BeforeFastestAndHdr = () => {
      const o = v8Print(JSON.parse(JSON.stringify(s1)));
      for (const x of o.frames) {
        x.emulsion = null;
        x.detail = v8Detail(x.detail);
        if (x.out) x.out = Object.assign(v8Print(x.out), { detail: v8Detail(x.out.detail) });
        delete x.fastest;
        delete x.hdr;
        x.peek = x.focus_probe;
        delete x.focus_probe;
      }
      return o;
    };
    const read = async (f) => {
      const o = s1BeforeFastestAndHdr();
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
    r.fromV3 = await (async () => {
      const o = s1BeforeFastestAndHdr();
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
  out.write = await inPage(async (one) => {
    lib.dir = await __kit.dirAt("t");
    await libRefresh();
    const r = { state: lib.state }, said = (p) => p.then(() => "written", (e) => e.message);
    r.names = [await libNewFolder("2026-11-26"), await libNewFolder("2026-11-25"),
               await libNewFolder("2026-11-27")].map((p) => p.id);
    const before = await __kit.texts("t");
    window.__calls = {};
    r.broken = await said(scanWrite("2026-11-26_002", one));
    r.newer = await said(scanWrite("2026-11-26_006", one));
    r.noJson = await said(scanWrite("2026-11-25_010", one));
    r.unfit = await said(scanWrite("2026-11-26_001", Object.assign({}, one, { ppi: "x" })));
    r.untouched = JSON.stringify(await __kit.texts("t")) === JSON.stringify(before);
    r.refusedCalls = { ...window.__calls };
    const { id, folder, record } = await libNewFolder("2026-11-26");
    r.id = id;
    r.made = await said(scanWrite(id, one, true));
    r.dirs = await __kit.dirs("t/scans/" + folder);
    r.read = await scanRead(id);
    r.taken = await said(scanWrite(id, one, true));
    const ps = ["a", "b", "c", "d", "e"].map((look) =>
      said(scanWrite(id, Object.assign({}, one, { paper: look }))));
    r.chain = await Promise.all(ps);
    r.last = (await scanRead(id)).scan.paper;
    const f = "scans/" + folder + "/" + record;
    r.calls = window.__calls[f];
    r.peak = window.__peak[f];
    await __kit.put("t/" + f, "{oops");
    r.overBroken = await said(scanWrite(id, one));
    r.brokenText = (await __kit.texts("t/scans/" + folder))[record];
    lib.dir = await __kit.dirAt("n");
    await libRefresh();
    r.closed = await said(scanWrite("2026-11-26_001", one));
    return r;
  }, one);
}

const LIB_PUT_PIECE_BYTES = 1 << 20;
async function libPut(dir, name) {
  const walk = (d, at = "") => readdirSync(d, { withFileTypes: true }).flatMap((e) =>
    e.isDirectory() ? walk(join(d, e.name), at + e.name + "/") : [at + e.name]);
  for (const path of walk(dir)) {
    const b = readFileSync(join(dir, path));
    for (let at = 0; at === 0 || at < b.length; at += LIB_PUT_PIECE_BYTES)
      await ev(`(async()=>{const p=${JSON.stringify(name + "/" + path)},i=p.lastIndexOf("/"),
        d=await __kit.dirAt(p.slice(0,i)),w=await (await d.getFileHandle(p.slice(i+1),{create:true}))
        .createWritable({keepExistingData:${at > 0}});await w.seek(${at});
        const s=atob(${JSON.stringify(b.subarray(at, at + LIB_PUT_PIECE_BYTES).toString("base64"))}),u=new Uint8Array(s.length);
        for(let k=0;k<s.length;k++)u[k]=s.charCodeAt(k);await w.write(u);await w.close()})()`);
  }
}
const RECORD_FILE_READS = `(()=>{if(window.__reads)return;window.__reads=[];
  const F=FileSystemFileHandle.prototype,gf=F.getFile,B=Blob.prototype,sl=B.slice;
  F.getFile=async function(){const p=await (await navigator.storage.getDirectory()).resolve(this),
    f=await gf.call(this);f.__path=p?p.join("/"):"?";f.__at=0;return f};
  B.slice=function(a,z,t){const b=sl.call(this,a,z,t);if(this.__path){const n=this.size,
    from=a===undefined?0:a<0?Math.max(n+a,0):Math.min(a,n);b.__path=this.__path;b.__at=this.__at+from}return b};
  for(const k of ["arrayBuffer","text","stream","bytes"]){const o=B[k];if(!o)continue;
    B[k]=function(...x){if(this.__path)__reads.push([k,this.__path,this.__at,this.size]);return o.apply(this,x)}}
  const cu=URL.createObjectURL;URL.createObjectURL=function(b){
    if(b&&b.__path)__reads.push(["url",b.__path,0,b.size]);return cu.call(URL,b)}})()`;
const TILES = `[...document.querySelectorAll("#lib .vw-scan")].map(s=>({id:s.dataset.id,state:s.dataset.state,
  note:s.querySelector("p.note").textContent,unknown:(s.querySelector(".vw-unknown")||{}).textContent||"",
  frames:[...s.querySelectorAll("figure")].map(f=>{const i=f.querySelector("img"),z=f.querySelector(".vw-size");
    return {n:+f.dataset.n,state:f.dataset.state,img:i?i.naturalWidth+"x"+i.naturalHeight:"",
      buttons:[...f.querySelectorAll("button")].map(b=>b.textContent),st:f.querySelector(".vw-st").textContent,size:z?z.textContent:"",say:f.querySelector(".vw-say").textContent}})}))`;
const VW_DRAWN = (n) => `vw.renderingFrameKey===""&&document.querySelectorAll("#lib .vw-scan").length===${n}` +
  `&&[...document.querySelectorAll("#lib img")].every(i=>i.complete&&i.naturalWidth>0)`;
async function vwRenderFrame(id, n) {
  const during = await ev(`(()=>{vwRender(${JSON.stringify(id)},${n});return vw.renderingFrameKey})()`);
  await until('vw.renderingFrameKey===""', "render " + id + "/" + n, 120000);
  return during;
}
const scanText = (id) => `__kit.texts("lib/scans/${id}").then(t=>t["scan.json"])`;
async function libviewer(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  await libPut(R().lib, "lib");
  out.newerBefore = await ev(scanText("2026-11-26_003"));
  await ev('window.__pick="lib";libPick().then(()=>lib.state)');
  await ev(RECORD_FILE_READS);
  await ev("window.__calls={}");
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(3), "the viewer", 60000);
  out.browse = { tiles: await ev(TILES), say: await ev('document.getElementById("vw-say").textContent'),
                 reads: await ev("__reads"), crumb: await ev('document.getElementById("crumb").textContent'),
                 nav: await ev('document.querySelector("nav [aria-current=page]").textContent') };
  out.look = { phone: await look1("library-390", 390, 844), wide: await look1("library-1280", 1280, 800) };
  await cdp("Emulation.clearDeviceMetricsOverride", {}, R().sid);
  await ev("__reads.length=0");
  const during = await vwRenderFrame("2026-11-26_001", 2);
  await until(VW_DRAWN(3), "drawn after render", 30000);
  out.r2 = { during, tiles: await ev(TILES), reads: await ev("__reads"),
             scan: await ev(scanText("2026-11-26_001")) };
  out.r2.jpg = await fileB64("scans/2026-11-26_001/out/02.jpg");
  out.r2.thumb = await fileB64("scans/2026-11-26_001/out/thumbs/02.jpg");
  await ev("__reads.length=0");
  await vwRenderFrame("2026-11-26_002", 1);
  await until(VW_DRAWN(3), "drawn after the edited raw's render", 30000);
  out.edited = { tiles: await ev(TILES), calls: await ev("window.__calls"), reads: await ev("__reads"),
                 scan: await ev(scanText("2026-11-26_002")) };
  await ev('__kit.rm("lib/scans/2026-11-26_001/out/01.jpg")');
  await ev('document.getElementById("vw-again").click()');
  await until(VW_DRAWN(3) + '&&document.querySelector(\'#lib .vw-scan[data-id="2026-11-26_001"] figure[data-n="1"]\').dataset.state==="not developed"',
              "not developed", 30000);
  out.back = { gone: await ev(TILES) };
  await ev("__reads.length=0");
  await vwRenderFrame("2026-11-26_001", 1);
  await until(VW_DRAWN(3), "drawn after the render", 30000);
  out.back.tiles = await ev(TILES);
  out.back.reads = await ev("__reads");
  out.back.jpg = await fileB64("scans/2026-11-26_001/out/01.jpg");
  out.back.scan = await ev(scanText("2026-11-26_001"));
  out.newer = await ev(scanText("2026-11-26_003"));
  out.calls = await ev("window.__calls");
  await editorBaseAndReset(out.editor = {});
  await androidHidesDngs(out.android = {});
}
const FRAME_2_OF_001 = `__kit.texts("lib/scans/2026-11-26_001").then(t=>JSON.parse(t["scan.json"]).frames.find(f=>f.n===2))`;
async function editorBaseAndReset(out) {
  await ev('edOpen("2026-11-26_001", 2)');
  await until("ed&&ed.ready", "the editor ready", 60000);
  out.title = await ev('document.getElementById("ed-title").textContent');
  await key(await ev('keyFor("c+")'));
  await until(`${FRAME_2_OF_001}.then(f=>f.cmyd[0]===4)`, "C+ kept", 30000);
  await dragSlider("ed-keys", "Highlights", 0.5, 0);
  await until(`${FRAME_2_OF_001}.then(f=>f.tone[2]===-100)`, "the highlights kept", 30000);
  out.toned = { sliders: await slidersIn("ed-keys"), focus: await ev("document.activeElement.tagName") };
  out.afterOverlappingRefusals = await ev(`(async()=>{
    await Promise.all([edSlide("tone",1,500),edSlide("tone",0,10)]);
    const refused=ed.frame.tone.slice();
    await edSlide("tone",3,7);
    return {refused,next:ed.frame.tone.slice()}})()`);
  await ev('document.getElementById("ed-cmp").click()');
  await until('!document.getElementById("ed-fb").hidden&&document.getElementById("ed-b").width>0', "base beside current", 30000);
  out.compare = await ev(`({pressed:document.getElementById("ed-cmp").getAttribute("aria-pressed"),
    captions:[...document.querySelectorAll("#ed-bed figcaption")].map(c=>c.textContent),
    differ:(()=>{const p=(id)=>{const c=document.getElementById(id);return [...c.getContext("2d").getImageData(0,0,c.width,c.height).data]};
      const a=p("ed-a"),b=p("ed-b");return a.length===b.length&&a.some((v,i)=>v!==b[i])})()})`);
  await ev('document.getElementById("ed-reset").click()');
  await until(`${FRAME_2_OF_001}.then(f=>f.cmyd.concat(f.tone).every(c=>c===0))`, "reset kept", 30000);
  out.reset = await ev(FRAME_2_OF_001);
  await ev('document.getElementById("ed-render").click()');
  await until(`vw.renderingFrameKey===""&&document.getElementById("ed-render").textContent==="Develop"`, "the editor's render", 120000);
  out.rendered = { frame: await ev(FRAME_2_OF_001), said: await ev('document.getElementById("ed-say").textContent') };
  await ev("edClose()");
  await until(VW_DRAWN(3), "the viewer after the editor", 30000);
}
const HIDE_DNGS_AS_ANDROID_CHROME_DOES = `(()=>{const D=FileSystemDirectoryHandle.prototype,en=D.entries,gf=D.getFileHandle;
  window.__entriesAsListed=en;D.entries=async function*(){for await(const e of en.call(this))if(!e[0].endsWith(".dng"))yield e};
  D.getFileHandle=function(n,o){if(n.endsWith(".dng"))return Promise.reject(new TypeError("Name is not allowed."));
    return gf.call(this,n,o)}})()`;
const PICK_THE_LIBRARY_WITH_THE_OLDER_PICKER = `(async()=>{const files=[];
  const walk=async(d,at)=>{for await(const [n,h] of __entriesAsListed.call(d)){
    if(h.kind==="directory"){await walk(h,at+n+"/");continue}
    const f=await h.getFile();Object.defineProperty(f,"webkitRelativePath",{value:at+n});files.push(f)}};
  await walk(await (await navigator.storage.getDirectory()).getDirectoryHandle("lib"),"lib/");
  const i=document.getElementById("vw-raws-picker");
  Object.defineProperty(i,"files",{value:files,configurable:true});i.dispatchEvent(new Event("change"))})()`;
const PICK_FILES_WITHOUT_THEIR_FOLDERS = `(()=>{const i=document.getElementById("vw-raws-picker");
  Object.defineProperty(i,"files",{value:[new File(["x"],"01.dng"),new File(["y"],"strip.dng")],configurable:true});
  i.dispatchEvent(new Event("change"))})()`;
const VW_FRAME_STATE_IS = (id, n, state) =>
  `document.querySelector('#lib .vw-scan[data-id="${id}"] figure[data-n="${n}"]').dataset.state===${JSON.stringify(state)}`;
const VW_RAWS_SHOWN = 'document.getElementById("vw-again").textContent==="Read the folder"';
async function androidHidesDngs(out) {
  await ev('__kit.rm("lib/scans/2026-11-26_001/out/02-2.jpg")');
  await ev('document.getElementById("vw-again").click()');
  await until(VW_DRAWN(3) + "&&" + VW_FRAME_STATE_IS("2026-11-26_001", 2, "not developed"), "frame 2 not developed", 30000);
  out.before = await ev(TILES);
  out.beforeRawsShown = await ev(VW_RAWS_SHOWN);
  out.beforeSay = await ev('document.getElementById("vw-say").textContent');
  await ev(HIDE_DNGS_AS_ANDROID_CHROME_DOES);
  await ev('document.getElementById("vw-again").click()');
  await until(VW_DRAWN(3) + "&&" + VW_RAWS_SHOWN + "&&" + VW_FRAME_STATE_IS("2026-11-26_001", 1, "raw missing"),
              "the raws hidden", 30000);
  out.hidden = { tiles: await ev(TILES), say: await ev('document.getElementById("vw-say").textContent') };
  await ev(PICK_THE_LIBRARY_WITH_THE_OLDER_PICKER);
  await until(VW_DRAWN(3) + "&&!(" + VW_RAWS_SHOWN + ")&&" + VW_FRAME_STATE_IS("2026-11-26_001", 1, "developed"),
              "the raws read from the older picker", 30000);
  out.picked = { tiles: await ev(TILES), say: await ev('document.getElementById("vw-say").textContent') };
  await ev(PICK_FILES_WITHOUT_THEIR_FOLDERS);
  await until(VW_DRAWN(3) + '&&document.getElementById("vw-say").textContent.startsWith("nothing from this library")',
              "the second pick refused", 30000);
  out.repicked = { tiles: await ev(TILES), say: await ev('document.getElementById("vw-say").textContent') };
  await vwRenderFrame("2026-11-26_001", 2);
  await until(VW_DRAWN(3), "drawn after the render from picked raws", 30000);
  out.rendered = await ev(TILES);
}

const SECTIONS = `Object.fromEntries([...document.querySelectorAll("#lib .vw-scan")].map(s=>[s.dataset.id,{
  frames:[...s.querySelectorAll("figure")].map(f=>[f.dataset.scan,+f.dataset.n]),
  notes:[...s.querySelectorAll("p.note:not(.vw-unknown)")].map(p=>p.textContent),
  unknown:[...s.querySelectorAll(".vw-unknown")].map(p=>p.textContent)}]))`;
const openedBy = async (name) => {
  await ev("location.hash=" + JSON.stringify("s=" + encodeURIComponent(name)));
  await until("cur!==" + JSON.stringify(R().openedLast || "") + "&&openScanId===cur", name + " opened", 30000);
  R().openedLast = await ev("cur");
  const opened = { id: R().openedLast, last: await ev('ls("last")') };
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden&&cur===""', "landing");
  return opened;
};
const FIRST_FOLDER_FILES = '__kit.texts("lib/scans/2026-12-24_001")';
async function mixedfolder(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  const numbered = (n) => V10_FRAME(n, { raw: Object.assign(V10_RAW(n, 4), { file: "raw/2_" + NN2(n) + ".dng" }) });
  await inPage(async (old, second, one) => {
    const P = __kit.put, J = (o) => JSON.stringify(o, null, 2), a = "lib/scans/2026-12-24_001/";
    await P("lib/library.json", '{"format": "flextight-library", "schema": 1}\n');
    await P(a + "scan.json", J(old));
    await P(a + "raw/01.dng", 4);
    await P(a + "out/01.jpg", 5);
    await P(a + "preview2.json", J(second));
    await P(a + "raw/2_07.dng", 4);
    await P(a + "preview3.json", "{broken");
    await P(a + "notes.txt", "mine");
    await P("lib/scans/My film.preview2/scan.json", J(one));
    await P("lib/scans/My film.preview2/raw/01.dng", 4);
    await libPick();
  }, V10_SCAN([V10_FRAME(1, { raw: V10_RAW(1, 4), out: V10_OUT(1) })]),
  V10_SCAN([numbered(7)], { emulsion: "generic-neg", holder: { choice: "35mm of preview 2", type: null, code: null, note: "" } }),
  V10_SCAN([V10_FRAME(1, { raw: V10_RAW(1, 4) })]));
  out.latest = await ev('libLatest("2026-12-24_001").then(r=>r.id)');
  await ev("recentShow()");
  out.recent = await ev('[...document.querySelectorAll("#recent a")].map(a=>decodeURIComponent(a.hash.slice(3)))');
  out.recentRow = await ev('[...document.querySelectorAll("#recent tr")].map(r=>[...r.cells].map(c=>c.textContent)).find(r=>r[1]==="35mm of preview 2")');
  out.emulsionNames = await ev('Object.fromEntries(ems.map(e=>[e.id,e.name]))');
  const before = await ev(FIRST_FOLDER_FILES);
  out.opened = {};
  for (const name of ["2026-12-24_001", "My film.preview2", "2026-12-24_001.preview1"])
    out.opened[name] = await openedBy(name);
  out.numbers = await inPage(async (one) => {
    const folder = "2026-12-24_001", next = await libNextPreview(folder), firsts = {};
    for (const id of [folder, folder + ".preview2", next.id]) firsts[id] = await libFirstFrame(id);
    window.__fail = async (n) => {
      if (n.endsWith("/preview4.json")) throw new Error("no room");
    };
    const D = FileSystemDirectoryHandle.prototype, remove = D.removeEntry, stillLocked = new Set(["preview4.json", "2026-12-25_001"]);
    D.removeEntry = function (name, options) {
      if (stillLocked.delete(name)) return Promise.reject(new DOMException("still locked", "NoModificationAllowedError"));
      return remove.call(this, name, options);
    };
    const refused = await scanWrite(next.id, one, true).then(() => "written", (e) => e.message),
      names = Object.keys(await __kit.texts("lib/scans/" + folder));
    window.__fail = async () => {
      throw new Error("no room");
    };
    await scanWrite((await libNewFolder("2026-12-25")).id, one, true).catch(() => {});
    const folders = (await __kit.dirs("lib/scans")).filter((d) => /^2026-12-25[^/]*\/$/.test(d)).map((d) => d.slice(0, -1));
    D.removeEntry = remove;
    const scans = await lib.dir.getDirectoryHandle("scans");
    for (const left of folders) await scans.removeEntry(left, { recursive: true });
    window.__fail = async () => {};
    return { next, firsts, refused, names, folders };
  }, V10_SCAN([]));
  const after = await ev(FIRST_FOLDER_FILES);
  out.filesUntouched = JSON.stringify(Object.entries(before).sort()) === JSON.stringify(Object.entries(after).sort());
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(2), "the library", 30000);
  out.sections = await ev(SECTIONS);
  await ev('vwSay("2026-12-24_001.preview2/7","said to preview 2")');
  out.said = await ev('[...document.querySelectorAll("#lib figure")].filter(f=>f.querySelector(".vw-say").textContent).map(f=>[f.dataset.scan,+f.dataset.n])');
  const DELETE_FIRST = `[...document.querySelectorAll("#lib .vw-scan")].find(s=>s.dataset.id==="2026-12-24_001").querySelector(".vw-del").click()`;
  await ev('window.__api=api;api=async()=>({tasks:[{strip:"2026-12-24_001.preview2",kind:"scan",state:"queued"}]})');
  await ev(DELETE_FIRST);
  await until('/stop it first/.test(document.getElementById("vw-say").textContent)', "delete refused");
  out.deleteRefused = await ev('document.getElementById("vw-say").textContent');
  await ev("api=window.__api");
  await ev(DELETE_FIRST);
  await until('document.getElementById("vw-dlg").open', "the question");
  out.deleteAsks = await ev('document.getElementById("vw-dq").textContent');
  await ev('document.getElementById("vw-dy").click()');
  await until(VW_DRAWN(1), "deleted", 30000);
  out.foldersAfterDelete = (await ev('__kit.dirs("lib/scans")')).filter((d) => d.split("/").length === 2).map((d) => d.slice(0, -1));
}
const FAIL_READS_OF = (path, errorName) => `(()=>{const F=FileSystemFileHandle.prototype,gf=window.__getFile||(window.__getFile=F.getFile);
  F.getFile=async function(){const p=await (await navigator.storage.getDirectory()).resolve(this);
    if(p&&p.join("/")===${JSON.stringify(path)})throw new DOMException("no read",${JSON.stringify(errorName)});return gf.call(this)}})()`;
const DELETE_CLICK = (folder) => `[...document.querySelectorAll("#lib .vw-scan")].find(s=>s.dataset.id===${JSON.stringify(folder)}).querySelector(".vw-del").click()`;
async function unreadablerecord(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  const withRaw = (n, base) => V10_SCAN([V10_FRAME(n, { raw: Object.assign(V10_RAW(n, 4), { file: "raw/" + base + ".dng" }) })]);
  await inPage(async (first, second, old, unscanned) => {
    const P = __kit.put, J = (o) => JSON.stringify(o, null, 2), at = "lib/scans/";
    await P("lib/library.json", '{"format": "flextight-library", "schema": 1}\n');
    await P(at + "A/preview1.json", J(first));
    await P(at + "A/raw/1_03.dng", 4);
    await P(at + "A/preview2.json", J(second));
    await P(at + "A/raw/2_09.dng", 4);
    await P(at + "B/scan.json", J(old));
    await P(at + "B/raw/01.dng", 4);
    await P(at + "C/preview1.json", J(unscanned));
    await P(at + "C/raw/preview1.dng", 4);
    await P(at + "C/raw/2_13.dng", 4);
    await P(at + "C/out/thumbs/2_13.jpg", 4);
    await libPick();
  }, withRaw(3, "1_03"), withRaw(9, "2_09"), withRaw(1, "01"),
  Object.assign(V10_SCAN([V10_FRAME(1, { decision: "pending" })]), { proxy: "raw/preview1.dng" }));
  await ev('location.hash="s=A.preview1"');
  await until('openScanId==="A.preview2"&&cur===openScanId', "preview 2 of A", 30000);
  await quiet(300);
  out.crumb = await ev('document.getElementById("crumb").textContent');
  out.leaving = await inPage(async () => {
    const asked = ft, header = partHeaderOrStandard, fresh = dmaxFromFreshScan, begins = [];
    const begin = async (duringTheBegin) => {
      cur = "A.preview2";
      await streamStart();
      const left = streamedPreview;
      window.dmaxFromFreshScan = () => {};
      ft.t = (op, t, ...a) => {
        if (op !== "streamBegin") return askedT(op, t, ...a);
        begins.push(a[5]);
        duringTheBegin();
        return Promise.reject(new Error("refused by the test"));
      };
      const grown = streamGrow({ cal: () => new Uint8Array(4), head: "", faul: null }, null, left);
      cur = "";
      await grown;
      return left;
    };
    const askedT = asked.t;
    try {
      const failed = await begin(() => {});
      const next = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 };
      const left = await begin(() => (streamedPreview = next));
      return { begins, failedDead: failed.dead, leftDead: left.dead, nextDead: next.dead };
    } finally {
      asked.t = askedT;
      window.dmaxFromFreshScan = fresh;
      cur = "A.preview2";
    }
  });
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden&&cur===""', "landing");
  await ev(FAIL_READS_OF("lib/scans/A/preview2.json", "NotReadableError"));
  const said = (call) => call + ".then((r)=>r,(e)=>String(e.name+': '+e.message))";
  out.latest = await ev(said('libLatest("A").then(r=>r.id)'));
  out.first = await ev(said('libFirstFrame("A.preview3")'));
  await ev('location.hash="s=A"');
  await until("cur", "A opened");
  await quiet(300);
  out.opened = await ev("[cur,openScanId]");
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(3), "the library", 5000).catch(() => {});
  out.sections = await ev(SECTIONS);
  await ev(FAIL_READS_OF("lib/scans/A/preview2.json", "NotAllowedError"));
  out.permissionLost = await ev(said('libLatest("A").then(r=>r.id)'));
  await ev("FileSystemFileHandle.prototype.getFile=window.__getFile");
  await ev("vwShow()");
  await ev('window.__api=api;api=async()=>({tasks:[{strip:"B",kind:"scan",state:"running"},{strip:"C.preview2",kind:"scan",state:"queued"}]})');
  const answered = 'document.getElementById("vw-dlg").open||/^delete C|deleted C/.test(document.getElementById("vw-say").textContent)';
  await ev(DELETE_CLICK("C"));
  await until(answered, "the live task's answer");
  out.refused = await ev('document.getElementById("vw-say").textContent');
  if (await ev('document.getElementById("vw-dlg").open')) await ev('document.getElementById("vw-dn").click()');
  await ev("api=window.__api;vwShow()");
  await until(VW_DRAWN(3), "redrawn", 5000).catch(() => {});
  out.asked = "deleted before";
  if (!(await ev('[...document.querySelectorAll("#lib .vw-scan")].some(s=>s.dataset.id==="C")'))) return;
  await ev(DELETE_CLICK("C"));
  await until(answered, "the question");
  const question = 'document.getElementById("vw-dlg").open&&document.getElementById("vw-dq").textContent';
  out.asked = await ev(question);
  if (out.asked) await ev('document.getElementById("vw-dn").click()');
  await inPage(async (scan) => {
    await __kit.put("lib/scans/D/preview1.json", JSON.stringify(scan));
    await __kit.put("lib/scans/D/raw/1_01.dng", 4);
  }, withRaw(1, "1_01"));
  await ev("window.__getFileHandleOfAll=FileSystemDirectoryHandle.prototype.getFileHandle;0");
  await ev(HIDE_DNGS_AS_ANDROID_CHROME_DOES);
  await ev("vwShow()");
  out.hiddenShown = (await ev(TILES)).find((s) => s.id === "D").frames.map((f) => f.state);
  await ev(DELETE_CLICK("D"));
  await until('document.getElementById("vw-dlg").open||/deleted D/.test(document.getElementById("vw-say").textContent)', "the hidden raw's question");
  out.askedWithTheRawHidden = await ev(question);
  if (out.askedWithTheRawHidden) await ev('document.getElementById("vw-dn").click()');
  await inPage(async () => {
    const hidden = FileSystemDirectoryHandle.prototype.getFileHandle;
    await __kit.put("lib/scans/E/preview1.json", "{broken");
    FileSystemDirectoryHandle.prototype.getFileHandle = window.__getFileHandleOfAll;
    await __kit.put("lib/scans/E/raw/1_01.dng", 4);
    FileSystemDirectoryHandle.prototype.getFileHandle = hidden;
  });
  await ev("vwShow()");
  await ev(DELETE_CLICK("E"));
  await until('document.getElementById("vw-dlg").open||/deleted E/.test(document.getElementById("vw-say").textContent)', "the unreadable record's question");
  out.askedWithNoReadableRecord = await ev(question);
}
const SHA_OF_FOLDER_FILES = (folder) => `(async()=>{const r={},walk=async(d,at)=>{for await(const [n,h] of d.entries())
  if(h.kind==="directory")await walk(h,at+n+"/");else r[at+n]=[...new Uint8Array(await crypto.subtle.digest("SHA-256",
  await (await h.getFile()).arrayBuffer()))].join();};await walk(await libFolder(${JSON.stringify(folder)}),"");return r})()`;
async function secondpreview(out) {
  await previewEnd();
  await onlyFrame1();
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].every(j=>j.closed)', "frame 1 written", 120000);
  await ev(WR_IDLE);
  await quiet();
  const before = await ev(SHA_OF_FOLDER_FILES(out.folder));
  await inPage(async (folder) => {
    const next = await libNextPreview(folder);
    await scanWrite(next.id, await scanNew(framesStartAtPpi(), "24x217", "generic-neg", true), true);
    await redo(next.id, "strip");
    await postPreview(next.id, "24x217");
    route();
  }, out.folder);
  await until("cur===" + JSON.stringify(out.folder + ".preview2") + "&&openScanId===cur", "preview 2 open", 30000);
  await previewEnd();
  await until("sel===7", "its first frame picked", 30000);
  out.numbers = await ev("frames.map(f=>f.n)");
  await until('autoName(7)', "the automatic names");
  out.autoName = await ev("autoName(7)");
  await ev("countdownMs=300");
  await key("Enter");
  await until('framesWithDngInLibrary.includes(7) && [...stripTasksById.values()].every(j=>j.closed)', "frame 7 written", 120000);
  await ev(WR_IDLE);
  await quiet();
  out.record = await scanNow();
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  out.idAfterReload = await ev("cur");
  out.numbersAfterReload = await ev("frames.map(f=>f.n)");
  out.replayError = await ev('document.getElementById("rst").classList.contains("err")&&document.getElementById("rst").textContent');
  const after = await ev(SHA_OF_FOLDER_FILES(out.folder));
  out.files = Object.keys(after).sort();
  out.changed = Object.keys(before).filter((n) => before[n] !== after[n]);
  await scanNow();
  const id = out.idAfterReload, beforeTheEdit = await ev(SHA_OF_FOLDER_FILES(out.folder)),
    frame7 = `scanRead(${JSON.stringify(id)}).then(r=>r.scan.frames.find(f=>f.n===7))`;
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(1), "the library", 30000);
  await ev(`edOpen(${JSON.stringify(id)},7)`);
  await until("ed&&ed.ready", "the editor ready", 60000);
  await key(await ev('keyFor("c+")'));
  await until(frame7 + ".then(f=>f.cmyd[0]===1)", "C+ kept", 30000);
  await ev('document.getElementById("ed-render").click()');
  await until(frame7 + '.then(f=>f.out.cmyd[0]===1)&&vw.renderingFrameKey===""', "developed again", 120000);
  await quiet();
  const afterTheEdit = await ev(SHA_OF_FOLDER_FILES(out.folder));
  out.edited = { frame: await ev(frame7),
                 changed: Object.keys(afterTheEdit).filter((n) => beforeTheEdit[n] !== afterTheEdit[n]).sort(),
                 gone: Object.keys(beforeTheEdit).filter((n) => !afterTheEdit[n]) };
}

const RECORD_OF = (folder, name) => `libFolder(${JSON.stringify(folder)}).then(d=>d.getFileHandle(${JSON.stringify(name)})).then(libText)`;
const ADD_IS_OFF = 'document.getElementById("add").disabled';
const BUTTON = (id) => `(b=>({text:b.textContent,off:b.disabled,title:b.title}))(document.getElementById("${id}"))`;
const click = (id, s = R().sid) => ev(`document.getElementById("${id}").click()`, s);
const COUNT_DIALOGS = `(()=>{const seen=()=>sessionStorage.dialogs=+(sessionStorage.dialogs||0)+1;
  HTMLDialogElement.prototype.showModal=seen;window.confirm=window.alert=window.prompt=seen})()`;
const PASSING_REASONS = {
  busy: "/^the scanner is busy/",
  any: "/^(the scanner is busy|this page is still|a scan is (starting|about to start)|frames are being queued|no scan is open)/",
};
async function addOncePast(reason) {
  await until(`!${reason}.test(document.getElementById("add").title)`, "add scan past " + reason, 20000);
  return ev(BUTTON("add"));
}
const DIALOGS_COUNTED = "+(sessionStorage.dialogs||0)";
const previewOpened = async (id) => {
  await until(`cur===${JSON.stringify(id)}&&openScanId===cur`, id + " open", 30000);
  await previewEnd();
};
const ADD_ENABLED = '!document.getElementById("add").disabled';
const LANDING_SHOWN = '!document.getElementById("landing").hidden&&cur===""';
const SHOWN = (id) => `document.getElementById("${id}").checkVisibility()`;
const SCAN_SCREEN_LINE = 'landing().then(()=>{const c=document.getElementById("cont");return [c.textContent,c.querySelector("a").getAttribute("href")]})';
const SCAN_CLICK_IS_OVER = '!startingScan&&!document.getElementById("scan").disabled';
async function pressScanOnTheScanScreen() {
  await ev('location.hash=""');
  await until(LANDING_SHOWN + "&&" + SCAN_CLICK_IS_OVER, "the Scan screen", 30000);
  await until('document.getElementById("holder").options.length>1', "the holders", 20000);
  await pickHolder("24x217");
  await click("scan");
}
const NOTHING_OPEN = "[...stripTasksById.values()].every(j=>j.closed)";
const countsOf = "frames.map(f=>f.n)";
async function addscan(out) {
  await cdp("Page.addScriptToEvaluateOnNewDocument", { source: COUNT_DIALOGS }, R().sid);
  await ev(COUNT_DIALOGS);
  const f = out.folder;
  out.disabled = { previewing: await ev(ADD_IS_OFF) };
  releaseGatedStream();
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await until(ADD_ENABLED, "buttons on after the preview", 20000);
  await pick(6);
  await key("x");
  await ev("window.__savingEnds=new Promise(y=>window.__endSaving=y);window.__fail=async n=>{if(/1_01\\.dng$/.test(n))await __savingEnds}");
  await pick(1);
  await key("Enter");
  out.disabled.countdown = await until("cancelCountdown&&" + ADD_IS_OFF, "countdown");
  await ev("countdownMs=300;maybeStart()");
  out.disabled.scanning = await until('task&&task.kind==="scan"&&task.srv==="running"&&' + ADD_IS_OFF, "scanning");
  out.disabled.saving = await until("writersByWindowTask.size&&lastQ.tasks.every(t=>ended(t.state))&&" + ADD_IS_OFF, "saving", 120000);
  out.savingTitle = await ev('document.getElementById("add").title');
  await ev("__endSaving()");
  await until("framesWithDngInLibrary.includes(1)&&" + NOTHING_OPEN, "frame 1 written", 120000);
  await until(ADD_ENABLED, "buttons on after saving", 60000);
  await ev('window.__fail=async n=>{if(/1_03\\.dng$/.test(n))throw new Error("no room")}');
  await pick(3);
  await key("Enter");
  await until(markIs(3, "retry") + "&&" + NOTHING_OPEN, "frame 3 not saved", 60000);
  await ev("window.__fail=async()=>{}");
  await until(ADD_ENABLED, "buttons on after the failed frame", 20000);
  out.disabled.idle = await ev(ADD_IS_OFF);
  out.decision3Before = (await scanNow()).frames.find((x) => x.n === 3).decision;
  holdNextStreamAtGate();
  await click("add");
  await until("cur===" + JSON.stringify(f + ".preview2") + "&&openScanId===cur&&frames.length>0&&!!pvOpen()", "preview 2 streaming", 60000);
  out.preview1Before = await ev(RECORD_OF(f, "preview1.json"));
  out.decisions1 = Object.fromEntries(JSON.parse(out.preview1Before).frames.map((x) => [x.n, x.decision]));
  const shaBefore = await ev(SHA_OF_FOLDER_FILES(f));
  out.raw1Sha = shaBefore["raw/1_01.dng"];
  await reload();
  releaseGatedStream();
  await previewOpened(f + ".preview2");
  out.numbers2 = await ev(countsOf);
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  out.numbers2AfterReload = await ev(countsOf);
  await until("autoName(7)", "the automatic names");
  out.autoName7 = await ev("autoName(7)");
  await ev("countdownMs=300");
  await pick(7);
  await key("Enter");
  await until("framesWithDngInLibrary.includes(7)&&" + NOTHING_OPEN, "frame 7 written", 120000);
  await ev(COUNTDOWN_NEVER_ENDS);
  await pick(8);
  await key("Enter");
  await until(decIs(8, "confirmed") + ".then(yes=>yes&&!!cancelCountdown)", "frame 8 confirmed");
  await ev("cancelStart()");
  await ev(WR_IDLE);
  await until(ADD_ENABLED, "add scan offered", 20000);
  await click("add");
  await previewOpened(f + ".preview3");
  out.numbers3 = await ev(countsOf);
  out.decision8 = JSON.parse(await ev(RECORD_OF(f, "preview2.json"))).frames.find((x) => x.n === 8).decision;
  await quiet();
  const openedAgainPosts = async () => {
    await ev('location.hash=""');
    await until(LANDING_SHOWN, "landing");
    await ev(KEEP_THE_TASKS_POSTED);
    await ev("countdownMs=1;location.hash=" + JSON.stringify("s=" + f));
    await until("cur&&openScanId===cur&&stripWhoseReviewHandlesItsQueue===cur&&frames.length===6", "opened again", 30000);
    await quiet();
    return ev("[cur,tasksPosted]");
  };
  [out.reopened, out.postedAfterReopening] = await openedAgainPosts();
  const shaAfter = await ev(SHA_OF_FOLDER_FILES(f));
  out.raw1ShaAfter = shaAfter["raw/1_01.dng"];
  out.preview1After = await ev(RECORD_OF(f, "preview1.json"));
  out.files = Object.keys(shaAfter);
  out.folders = await ev("lib.dir.getDirectoryHandle('scans').then(libList).then(m=>[...m.keys()])");
  await ev(`libFolder(${JSON.stringify(f)}).then(async d=>{await d.removeEntry("preview2.json");await d.removeEntry("preview3.json")})`);
  [out.reopenedFirst, out.postedForPreview1] = await openedAgainPosts();
  out.dialogsShown = await ev(DIALOGS_COUNTED);
}
const HOLD_THE_NEW_FRAMES = `(()=>{const turn=turnNewPreviewFramesRightSideUp;const go=new Promise(y=>window.__showTheFrames=y);
  turnNewPreviewFramesRightSideUp=async(...a)=>{await go;return turn(...a)}})()`;
const FRAME_PANEL = `(()=>{const t=id=>document.getElementById(id).textContent,n=document.getElementById("name"),
  controls=[...document.querySelectorAll("#rv aside :is(button,input)"),document.getElementById("fppi")];
  return {number:t("fno"),tab:t("ftab"),state:t("fst"),name:n.value,autoName:n.placeholder,clicks:t("keys"),
    isConfirmGreen:getComputedStyle(document.getElementById("ok")).backgroundColor==="rgb(53, 212, 111)",
    offered:controls.filter(c=>!c.disabled).map(c=>c.id),lit:controls.filter(toggleOn).map(c=>c.id)}})()`;
async function nextscan(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await pick(3);
  await key("w");
  await ev('(()=>{const n=document.getElementById("name");n.value="dog";n.dispatchEvent(new Event("change"))})()');
  await until('nm[3]==="dog"', "frame 3 named");
  out.withAFrame = await ev(FRAME_PANEL);
  await until(ADD_ENABLED, "buttons on", 20000);
  await ev(HOLD_THE_NEW_FRAMES);
  await click("add");
  const second = out.folder + ".preview2";
  await until("cur===" + JSON.stringify(second) + "&&openScanId===cur&&!!pvOpen()&&liveBar.line>0&&film", "preview 2 without a frame", 30000);
  out.crumb = await ev('document.getElementById("crumb").textContent');
  out.busyWithThePreview = await ev(BUTTON("add"));
  out.empty = await ev(FRAME_PANEL);
  for (const k of ["Enter", "x", "w", "g", "+", "m", "ArrowRight"]) await key(k);
  await ev('(()=>{const n=document.getElementById("name");n.value="cat";n.dispatchEvent(new Event("change"))})()');
  await sleep(300);
  out.keptWithoutAFrame = await ev("({dec,nm,kk,turns,frameProbeOverride,sel})");
  await ev('document.getElementById("name").value="";__showTheFrames()');
  await previewOpened(second);
  await until("sel===7", "the first new frame picked", 20000);
  await until("autoName(7)", "the automatic names");
  out.picked = await ev(FRAME_PANEL);

  await ev("countdownMs=300");
  holdNextStreamAtGate();
  await confirmFrame(7);
  await until("/frame 7: saving [1-9]\\d* %/.test(" + QSW + ")", "frame 7 partly written", 120000);
  out.busyWithAFrame = await ev(BUTTON("add"));
  await click("stop");
  releaseGatedStream();
  await until(NOTHING_LIVE, "stopped", 60000);
}
const NOTHING_LIVE = "lastQ.tasks.every(t=>ended(t.state))&&" + NOTHING_OPEN;
const DECISIONS_IN = (folder, name = "preview1.json") => RECORD_OF(folder, name) +
  ".then(t=>Object.fromEntries(JSON.parse(t).frames.map(f=>[f.n,f.decision])))";
const STOP_ENABLED = '!document.getElementById("stop").disabled';
async function confirmFrame(n) {
  await pick(n);
  await key("Enter");
}
async function frame1ScannedThenFrame2AtTheGate() {
  await previewEnd();
  await ev("countdownMs=300");
  releaseGatedStream();
  await confirmFrame(1);
}
async function stopsaving(out) {
  const f = out.folder;
  await ev("window.__savingEnds=new Promise(y=>window.__endSaving=y);window.__fail=async n=>{if(/1_01\\.dng$/.test(n))await __savingEnds}");
  await frame1ScannedThenFrame2AtTheGate();
  await until("writersByWindowTask.size&&lastQ.tasks.every(t=>ended(t.state))", "frame 1 is being saved", 120000);
  out.stopWhileOnlySaving = await ev(BUTTON("stop"));
  holdNextStreamAtGate();
  await confirmFrame(2);
  await until("writersByWindowTask.size===2&&" + STOP_ENABLED, "frame 2 scanning", 60000);
  await click("stop");
  releaseGatedStream();
  await until("lastQ.tasks.every(t=>ended(t.state))", "stopped", 60000);
  await until("writersByWindowTask.size===1", "only frame 1 is being saved", 20000);
  out.whileSaving = { stop: await ev(BUTTON("stop")), add: await addOncePast(PASSING_REASONS.busy) };
  await ev("__endSaving()");
  await until("framesWithDngInLibrary.includes(1)&&" + NOTHING_OPEN, "frame 1 written", 60000);
  await until(ADD_ENABLED, "buttons on after saving", 60000);
  await quiet();
  const frames = (await scanNow()).frames;
  out.frames = Object.fromEntries(frames.map((x) => [x.n, [x.decision, !!x.raw, !!x.out]]));
  out.files = Object.keys(await ev(SHA_OF_FOLDER_FILES(f)));
}
const POST_A_SCAN_OF = (strip, frames) => '(async()=>(await post("/api/tasks",{strip:' + JSON.stringify(strip) + ',kind:"scan",name:"blk",' +
  'window:{x:5000,y:5000,w:2000,h:1000,ppi:1000,bin:0},focus:{sweep:[-500,0,500],crop:{x:5000,y:5000,w:200,h:500}},frames:' +
  JSON.stringify(frames) + ',then:"wait",holder:"24x217"})).id)()';
async function stoppreview(out) {
  out.scanScreenLine = await ev(SCAN_SCREEN_LINE);
  const f = out.folder;
  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(1);
  await until(decIs(1, "confirmed"), "frame 1 confirmed during the preview");
  out.during = [await ev(BUTTON("stop")), await ev(BUTTON("add"))];
  await click("stop");
  releaseGatedStream();
  await until(NOTHING_LIVE, "the preview stopped", 60000);
  await until("!!cancelCountdown", "frame 1 about to start", 20000);
  await click("tc");
  await until(ADD_ENABLED, "add scan after a stopped preview", 20000);
  await click("add");
  await previewOpened(f + ".preview2");
  out.decisions = await ev(DECISIONS_IN(f));
  out.numbers2 = await ev(countsOf);
}
const KEEP_EVERY_STATUS_SAID = '(()=>{window.__said=[];const rst=document.getElementById("rst");' +
  'new MutationObserver(()=>__said.push(rst.textContent)).observe(rst,{childList:true,characterData:true,subtree:true})})()';
async function frame2StoppedAndFrame3Cleared(out) {
  await frame1ScannedThenFrame2AtTheGate();
  await until("framesWithDngInLibrary.includes(1)&&" + NOTHING_OPEN, "frame 1 written", 120000);
  await ev(WR_IDLE);
  await quiet();
  const f = out.folder;
  out.raw1ShaBefore = (await ev(SHA_OF_FOLDER_FILES(f)))["raw/1_01.dng"];
  await ev(KEEP_EVERY_STATUS_SAID);
  holdNextStreamAtGate();
  await confirmFrame(2);
  await until("/frame 2: saving [1-9]\\d* %/.test(" + QSW + ")", "frame 2 partly written", 120000);
  out.scanScreenLine = await ev(SCAN_SCREEN_LINE);
  await confirmFrame(3);
  await until('jobOf(3)&&jobOf(3).state==="queued"', "frame 3 queued", 20000);
  await until(SHOWN("clr"), "clear queue shown", 20000);
  await click("clr");
  await until(markIs(3, "retry"), "the queue cleared", 20000);
  out.isClearShown = await ev(SHOWN("clr"));
  await click("stop");
  await until('document.getElementById("rst").textContent==="stopping …"', "stopping said", 20000);
  releaseGatedStream();
  await until(NOTHING_LIVE + "&&" + markIs(2, "retry"), "stopped", 60000);
  out.said = await ev("__said");
  await ev(WR_IDLE);
  await quiet();
  out.labels = await labels();
  out.decisionsAfterStop = await ev(DECISIONS_IN(f));
  await ev(COUNTDOWN_NEVER_ENDS);
}
async function stopthenadd(out) {
  await frame2StoppedAndFrame3Cleared(out);
  const f = out.folder;
  await until(ADD_ENABLED, "add scan after a stop", 20000);
  await click("add");
  await previewOpened(f + ".preview2");
  await quiet();
  out.decisions = await ev(DECISIONS_IN(f));
  const after = await ev(SHA_OF_FOLDER_FILES(f));
  out.raw1ShaAfter = after["raw/1_01.dng"];
  out.files = Object.keys(after);
  await cdp("Page.addScriptToEvaluateOnNewDocument", { source: KEEP_THE_TASKS_POSTED }, R().sid);
  const postedWhenOpened = async (id) => {
    await reload();
    await until("typeof countdownMs!=='undefined'", "the review's code", 20000);
    await ev("countdownMs=1");
    await until("openScanId===" + JSON.stringify(f + id) + "&&stripWhoseReviewHandlesItsQueue===cur&&frames.length===6", id + " open again", 30000);
    await quiet();
    return ev("[tasksPosted.length,!!cancelCountdown]");
  };
  out.postedByPreview2 = await postedWhenOpened(".preview2");
  await ev(`libFolder(${JSON.stringify(f)}).then(d=>d.removeEntry("preview2.json"))`);
  out.postedByPreview1 = await postedWhenOpened(".preview1");
}
async function stopthenscan(out) {
  await frame2StoppedAndFrame3Cleared(out);
  const f = out.folder;
  await cdp("Page.addScriptToEvaluateOnNewDocument", { source: KEEP_THE_TASKS_POSTED }, R().sid);
  await pressScanOnTheScanScreen();
  await until("cur&&cur!==" + JSON.stringify(f + ".preview1") + "&&openScanId===cur&&!startingScan", "the new scan", 30000);
  await previewEnd();
  await quiet();
  out.decisions = await ev(DECISIONS_IN(f));
  await ev('location.hash="s=' + f + '"');
  await reload();
  await until("typeof countdownMs!=='undefined'", "the review's code", 20000);
  await ev("countdownMs=1");
  await until("openScanId===" + JSON.stringify(f + ".preview1") + "&&stripWhoseReviewHandlesItsQueue===cur&&frames.length===6", "the old scan open again", 30000);
  await quiet();
  out.postedWhenOpenedAgain = await ev("[tasksPosted.length,!!cancelCountdown]");
}
const COUNTDOWN_STATE = '({isCounting:!!cancelCountdown,isToastShown:!document.getElementById("toast").hidden})';
async function scanincountdown(out) {
  await previewEnd();
  await quiet();
  await ev("countdownMs=1500");
  await confirmFrame(1);
  await until("!!cancelCountdown", "the countdown", 20000);
  await ev('window.__stale=qSync;qSync=()=>Promise.reject(new Error("the table fails"));queueTable.key="stale"');
  await sleep(2500);
  out.afterAFailure = { ...(await ev(COUNTDOWN_STATE)), said: await rst(), add: await addOncePast(PASSING_REASONS.any) };
  await ev("qSync=__stale;" + COUNTDOWN_NEVER_ENDS);
  await ev("tasksPosted.length=0");
  await confirmFrame(2);
  await until("!!cancelCountdown", "the countdown again", 20000);
  out.addWhileCounting = await ev(BUTTON("add"));
  await pressScanOnTheScanScreen();
  await until("!startingScan&&(cur||document.getElementById('st').classList.contains('err'))", "the press is over", 30000);
  out.said = await ev(SAID_ON_THE_SCAN_SCREEN);
  out.isAnotherScan = await ev("!!cur&&cur!==" + JSON.stringify(out.folder + ".preview1"));
  out.countdown = await ev(COUNTDOWN_STATE);
  await previewEnd();
  out.posted = await ev("tasksPosted.map(t=>t.kind)");
  out.decisions = await ev(DECISIONS_IN(out.folder));
}
const HOLD_THE_STREAM_OF = (td) => `(()=>{const td=${td},msg=td.msg;window.__held=[];td.msg=d=>{__held.push(d)};
  window.__letTheStreamGo=()=>{delete td.msg;for(const d of __held.splice(0))msg.call(td,d)};return 0})()`;
const TASK_ENDS_JUST_BEFORE_ITS_DELETE = `(()=>{const f0=window.fetch;window.__deleting=0;window.fetch=async(u,o)=>{
  const id=(String(u).match(/^\\/api\\/tasks\\/(\\d+)$/)||[])[1];
  if(!id||!o||o.method!=="DELETE")return f0(u,o);
  window.__deleting=1;
  for(;;){const t=(await (await f0("/api/tasks",{headers:H()})).json()).tasks.find(t=>t.id===+id);
    window.__stateAtDelete=t&&t.state;if(!t||ended(t.state))break}
  window.fetch=f0;const r=await f0(u,o);window.__was=(await r.clone().json()).was;return r}})()`;
async function stopended(out) {
  const f = out.folder;
  await previewEnd();
  await ev("countdownMs=300");
  await confirmFrame(1);
  await until("/frame 1: saving [1-9]\\d* %/.test(" + QSW + ")", "frame 1 partly written", 120000);
  await ev(HOLD_THE_STREAM_OF("task.td"));
  await ev("eventStream.close();" + TASK_ENDS_JUST_BEFORE_ITS_DELETE);
  await click("stop");
  await until("__deleting", "the DELETE is on its way", 20000);
  releaseGatedStream();
  await until("window.__was", "the DELETE is answered", 60000);
  out.deleted = await ev("[__stateAtDelete,__was]");
  await ev("__letTheStreamGo();watchQ()");
  await sleep(5000);
  await quiet();
  out.said = await rst();
  out.isClosed = await ev(NOTHING_OPEN);
  out.add = await addOncePast(PASSING_REASONS.any);
  out.frame1 = (await scanNow()).frames.map((x) => [x.decision, !!x.raw])[0];
  out.files = Object.keys(await ev(SHA_OF_FOLDER_FILES(f)));
}
const SAID_ON_THE_SCAN_SCREEN = 'document.getElementById("st").textContent';
async function leftunread(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await quiet();
  await ev(KIT);
  const record = V10_SCAN([V10_FRAME(1), V10_FRAME(2, { raw: { ...V10_RAW(2, 4), file: "raw/1_02.dng" } }), V10_FRAME(3, { decision: "skipped" })]);
  const put = (at, text) => inPage((at, text) => __kit.put("lib/scans/" + at + "/preview1.json", text), at, text);
  for (const folder of ["T", "W", "X"]) await put(folder, JSON.stringify(record));
  await put("U", "{");
  await REOPEN(out.folder);
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  for (const folder of ["W", "X"]) {
    const id = await ev(POST_A_SCAN_OF(folder + ".preview1", [1]));
    await ev(`api("/api/tasks/${id}",{method:"DELETE"}).then(()=>0)`);
    await until(`lastQ.tasks.some(t=>t.id===${id}&&ended(t.state))`, folder + " stopped", 20000);
  }
  await ev(FAIL_READS_OF("lib/scans/X/preview1.json", "NotReadableError"));
  await ev("window.__writes=new Promise(y=>window.__letWrite=y);window.__fail=async n=>{if(/W\\/preview1\\.json$/.test(n))await __writes};0");
  const later = structuredClone(record);
  later.frames[2].decision = "pending";
  await inPage((scan) => { scanWrite("W.preview1", scan); }, later);
  await ev('ls("last","U")');
  await pressScanOnTheScanScreen();
  await until("startingScan", "the start waits for W", 20000);
  await sleep(500);
  out.isWaitingForW = await ev("startingScan");
  await ev("__letWrite()");
  await until("cur&&openScanId===cur&&!startingScan", "a new scan although U cannot be read", 30000);
  out.decisionsW = await ev(DECISIONS_IN("W"));
  out.rememberedAtTheStart = JSON.parse(await ev('ls("undecideOnceOpened")')).sort();
  await until("lastQ.tasks.length&&lastQ.tasks.every(t=>ended(t.state))&&stripTasksById.size&&" + NOTHING_OPEN, "its preview ended", 90000);
  await quiet();
  await ev(KIT);
  await put("U", JSON.stringify(record));
  await ev('ls("undecideOnceOpened",JSON.stringify([...JSON.parse(ls("undecideOnceOpened")||"[]"),"T.preview1"]))');
  await cdp("Page.addScriptToEvaluateOnNewDocument", { source: KEEP_THE_TASKS_POSTED }, R().sid);
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  await ev(`countdownMs=1;(()=>{const pm=W.postMessage.bind(W);W.postMessage=(m,t)=>{
    if(m.op!=="libraryRules"||m.a[0]!=="leave")return pm(m,t);W.postMessage=pm;window.__letLeave=()=>pm(m,t)}})()`);
  await ev('location.hash="s=T"');
  await until("window.__letLeave", "T is being undecided", 30000);
  const opened = async (folder) => {
    await ev('location.hash="s=' + folder + '"');
    await until('openScanId==="' + folder + '.preview1"&&stripWhoseReviewHandlesItsQueue===cur', folder + " open", 30000);
  };
  await ev('location.hash="s=X"');
  await until('openScanId!=="T.preview1"', "T left", 20000);
  await ev("__letLeave()");
  for (const folder of ["X", "U"]) {
    await opened(folder);
    await quiet();
  }
  out.posted = await ev("tasksPosted.length");
  out.decisions = {};
  for (const folder of ["T", "U", "X"]) out.decisions[folder] = await ev(DECISIONS_IN(folder));
  out.remembered = await ev('ls("undecideOnceOpened")');
}
async function openPlantedLibrary() {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  await ev(KEEP_THE_TASKS_POSTED);
  await ev('ls("ppi","525")');
  await inPage(() => __kit.put("lib/library.json", '{"format": "flextight-library", "schema": 1}\n'));
}
async function addtoold(out) {
  await openPlantedLibrary();
  const rawless = [3, 4, 5],
    frames = [1, 2, 3, 4, 5, 6].map((n) => V10_FRAME(n, {
      decision: n === 4 ? "skipped" : n === 5 ? "pending" : "confirmed",
      raw: rawless.includes(n) ? null : V10_RAW(n, 4), out: n === 1 ? V10_OUT(1) : null })),
    film = { emulsion: "kodak-t-max-100", paper: "ilford-fb-grade-4",
             holder: { choice: "24x217", type: "24x217", code: "0A1F", note: "" } };
  await inPage(async (scan) => {
    const at = "lib/scans/2025-01-02_001/";
    await __kit.put(at + "scan.json", JSON.stringify(scan, null, 2) + "\n");
    for (const n of ["01", "02", "06"]) await __kit.put(at + "raw/" + n + ".dng", 4);
    await __kit.put(at + "raw/preview.dng", 5);
    await __kit.put(at + "out/01.jpg", 6);
    await __kit.put(at + "out/thumbs/01.jpg", 7);
    await libPick();
  }, V10_SCAN(frames, film));
  const old = SHA_OF_FOLDER_FILES("2025-01-02_001"), record = RECORD_OF("2025-01-02_001", "scan.json"),
    before = await ev(old);
  out.recordBefore = await ev(record);
  await ev('location.hash="s=2025-01-02_001"');
  await until(ADD_ENABLED, "add scan in an old scan", 30000);
  await click("add");
  await previewOpened("2025-01-02_001.preview2");
  out.numbers = await ev(countsOf);
  await scanNow();
  const after = await ev(old);
  out.recordAfter = await ev(record);
  out.changed = Object.keys(before).filter((n) => before[n] !== after[n]);
  out.added = Object.keys(after).filter((n) => !before[n]).sort();
  out.record2 = JSON.parse(await ev(RECORD_OF("2025-01-02_001", "preview2.json")));
}
const REFUSE_POSTS = `(()=>{const f0=window.fetch;window.__posts="refuse";window.fetch=async(u,o)=>{
  if(String(u)==="/api/tasks"&&!(o&&o.method)&&window.__isServerSilent)throw new TypeError("no answer");
  if(String(u)==="/api/tasks"&&!(o&&o.method)&&window.__heldAsk){const held=__heldAsk;window.__heldAsk=null;window.__isAskHeld=1;await held}
  if(String(u)==="/api/tasks"&&!(o&&o.method)&&window.__tasksSaidOnce){const tasks=__tasksSaidOnce;window.__tasksSaidOnce=null;
    return new Response(JSON.stringify({...lastQ,tasks}))}
  if(String(u)==="/api/tasks"&&!(o&&o.method)&&window.__takenMeanwhile)
    return new Response(JSON.stringify({...lastQ,tasks:[{id:99,strip:"elsewhere.preview1",kind:"preview",state:"running"}]}));
  if(String(u)!=="/api/tasks"||!o||o.method!=="POST"||__posts==="pass")return f0(u,o);
  if(__posts==="no answer"){window.__isServerSilent=1;throw new TypeError("no answer")}
  if(__posts==="never arrives")throw new TypeError("no answer");
  if(__posts==="refuse")return new Response('{"error":"refused by the test"}',{status:400});
  await f0(u,o);throw new TypeError("the answer was lost")}})()`;
const SCAN_FOLDERS = "lib.dir.getDirectoryHandle('scans').then(libList).then(m=>[...m.keys()].sort())";
async function addrefused(out) {
  await previewEnd();
  await until(ADD_ENABLED, "buttons on", 20000);
  const f = out.folder, rstNow = 'document.getElementById("rst").textContent',
    refused = async (button) => {
      await ev('st("")');
      await click(button);
      await until("!startingScan&&" + rstNow, "refusal said", 30000);
      return { said: await rst(), cur: await ev("[cur,openScanId,location.hash]"), folders: await ev(SCAN_FOLDERS),
               files: Object.keys(await ev(SHA_OF_FOLDER_FILES(f))).filter((n) => n.endsWith(".json")) };
    };
  await ev(COUNTDOWN_NEVER_ENDS);
  await pick(2);
  await key("Enter");
  await until("!!cancelCountdown", "frame 2 confirmed");
  await ev("cancelStart()");
  await until(ADD_ENABLED, "buttons on again", 20000);
  await ev('window.__fail=async n=>{if(/preview1\\.json$/.test(n))throw new Error("no room")}');
  out.notUndecided = await refused("add");
  await ev("window.__fail=async()=>{}");
  await ev("cancelStart()");
  await until(ADD_ENABLED, "buttons on after the failed save", 20000);
  await ev('dec[2]="confirmed"');
  await ev(REFUSE_POSTS);
  await ev("tasksPosted.length=0;countdownMs=1;window.__writes2=new Promise(y=>window.__goOn=y);" +
    "window.__fail=async n=>{if(/preview2\\.json$/.test(n)){window.__writing2=1;await __writes2}}");
  await click("add");
  await until("window.__writing2", "the new record is being written");
  await pick(1);
  await key("Enter");
  await ev("maybeStart()");
  await ev("enqueue([1,2])");
  await sleep(300);
  await ev("__goOn()");
  await until("!startingScan", "refused", 30000);
  out.duringTheStart = { decisions: await ev("[dec[1]||'pending',dec[2]]"), shown: (await labels()).slice(0, 2), said: await rst() };
  out.addRefused = await refused("add");
  await ev('window.__fail=async n=>{if(/preview2\\.json$/.test(n))window.__takenMeanwhile=1}');
  out.takenMeanwhile = await refused("add");
  await ev("window.__takenMeanwhile=0;window.__fail=async()=>{}");
  await until(ADD_ENABLED, "buttons on after the refusals", 20000);
  await quiet();
  await pressScanOnTheScanScreen();
  await until(SCAN_CLICK_IS_OVER, "the new scan refused", 30000);
  out.newRefused = { said: await ev(SAID_ON_THE_SCAN_SCREEN), cur: await ev("[cur,openScanId,location.hash]"), folders: await ev(SCAN_FOLDERS),
                     files: Object.keys(await ev(SHA_OF_FOLDER_FILES(f))).filter((n) => n.endsWith(".json")) };
  await quiet();
  out.posted = await ev("tasksPosted.filter(t=>t.kind!=='preview').length");
  await ev('__posts="lose the answer"');
  await ev('document.getElementById("scan").click();document.getElementById("scan").click()');
  await until("openScanId!==" + JSON.stringify(out.strip) + "&&openScanId&&openScanId===cur", "the new scan", 30000);
  await previewEnd();
  out.after = { folders: await ev(SCAN_FOLDERS), cur: await ev("cur"), numbers: await ev(countsOf) };
}
async function folderfull(out) {
  await openPlantedLibrary();
  await inPage(async (scan) => {
    await __kit.put("lib/scans/A/preview1.json", JSON.stringify(scan));
    await libPick();
  }, V10_SCAN([V10_FRAME(97, { decision: "pending" })], { holder: { choice: "24x217", type: "24x217", code: "0A1F", note: "" } }));
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev('location.hash="s=A"');
  await until("openScanId===cur&&" + ADD_ENABLED, "add scan offered", 30000);
  await click("add");
  await previewOpened("A.preview2");
  out.numbers = await ev(countsOf);
  await until('/99/.test(document.getElementById("add").title)', "the folder is full", 20000);
  out.add = await ev(BUTTON("add"));
  await ev("tasksPosted.length=0");
  await pick(100);
  await key("Enter");
  await until('/99 frames/.test(document.getElementById("rst").textContent)', "frame 100 refused");
  out.said = await rst();
  out.decided100 = await ev("[dec[100]||'pending',!!cancelCountdown,drawnFrameMarks.some(m=>m.n===100)]");
  await pick(99);
  await key("Enter");
  await until("!!cancelCountdown", "frame 99 confirmed");
  await ev("cancelStart()");
  await pick(99);
  await ev("splitCutPreviewPx=0;lastFrameTap=null;splitFrame()");
  await editSettled();
  out.afterSplit = await ev("frames.map(f=>[f.n,dec[f.n]||'pending'])");
  await ev('dec[101]="confirmed";scanSave().then(()=>enqueue([100,101]))');
  await quiet();
  out.postedPast99 = await ev("tasksPosted.length");
  await reload();
  await ev(KEEP_THE_TASKS_POSTED);
  await ev("countdownMs=100");
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  out.decided101AfterReload = await ev("dec[101]");
  await until("framesWithDngInLibrary.includes(99)&&" + NOTHING_OPEN, "frame 99 written", 120000);
  await ev(WR_IDLE);
  await quiet();
  out.posted = await ev("tasksPosted.map(t=>t.frames)");
  await ev('rescan.add(100);dec[100]="confirmed";framesWithDngInLibrary.push(100);maybeStart()');
  await quiet();
  out.postedRescanOf100 = await ev("[!!cancelCountdown,tasksPosted.length]");
  await ev('rescan.clear();st("");' + "window.__asked=0;document.getElementById('dlg').showModal=()=>{window.__asked=1};qSync()");
  out.crop100 = await ev('(async()=>{const f=frame(100),x=f.x;await Promise.race([crop(f,{x:f.x+4,y:f.y,w:f.w-8,h:f.h}),new Promise(y=>setTimeout(y,2000))]);' +
    'return {said:document.getElementById("rst").textContent,asked:window.__asked,moved:frame(100).x-x,rescan:rescan.has(100)}})()');
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await until(SCAN_CLICK_IS_OVER, "scan offered", 20000);
  out.scan = await ev(BUTTON("scan"));
}
const STARTED_BY_ITSELF = "[!!cancelCountdown,!document.getElementById('toast').hidden,tasksPosted.filter(t=>t.kind!=='preview').length]";
async function clickRefused(button) {
  await ev('st("")');
  await click(button);
  await until("!startingScan&&" + 'document.getElementById("rst").textContent', "refusal said", 30000);
  const said = await rst();
  await quiet();
  return { said, started: await ev(STARTED_BY_ITSELF) };
}
async function refusedstart(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await pick(2);
  await key("Enter");
  await until("!!cancelCountdown", "frame 2 confirmed");
  await ev("cancelStart()");
  await until(ADD_ENABLED, "buttons on", 20000);
  await ev(REFUSE_POSTS);
  await ev("tasksPosted.length=0;window.__takenMeanwhile=1");
  out.beforeUndeciding = await clickRefused("add");
  out.decided2 = await ev("dec[2]");
  await ev("cancelStart();window.__takenMeanwhile=0");
  await until(ADD_ENABLED, "buttons on", 20000);
  await ev('window.__fail=async n=>{if(/preview1\\.json$/.test(n))throw new Error("no room")}');
  out.saveFailed = await clickRefused("add");
  await ev("cancelStart();window.__fail=async()=>{}");
  await until(ADD_ENABLED, "buttons on", 20000);
  out.savedOnTheSecondTry = await clickRefused("add");
  out.onDisk2 = (JSON.parse(await ev(RECORD_OF(out.folder, "preview1.json")))).frames.find((x) => x.n === 2).decision;
  await ev('openScan.frames.find(x=>x.n===1).raw=' + JSON.stringify(V10_RAW(1, 4)) +
    ';dec[1]="confirmed";framesWithDngInLibrary.push(1);rescan.add(1);qSync()');
  out.todoWithARescan = await ev(afterQueueTableSync("queueTable.todo"));
  out.rescanWaiting = await clickRefused("add");
  await ev("cancelStart();rescan.clear();tasksPosted.length=0;window.__heldAsk=new Promise(y=>window.__answerAsk=y);0");
  await click("again");
  await until("window.__isAskHeld", "Preview again asks the server");
  await ev('__posts="count"');
  await ev("startingScan=true;__answerAsk()");
  await sleep(500);
  out.againDuringAStart = await ev("tasksPosted.length");
  await ev("startingScan=false;addButtonShow()");
  await until(ADD_ENABLED, "buttons on", 20000);
  await ev('__posts="refuse";window.__libPlace=libPlace;libPlace=async()=>{throw new Error("the disk is gone")}');
  out.placeFailed = await clickRefused("add").catch((e) => ({ said: e.message }));
  await ev("libPlace=__libPlace");
  await ev('openScan.frames.find(x=>x.n===2).decision="confirmed";tasksPosted.length=0;__posts="count";window.__redo=redo;' +
    'redo=()=>new Promise(y=>window.__redone=y);window.__recovered=0;recover(cur,openScan.job).catch(()=>{}).finally(()=>window.__recovered=1);0');
  await until("window.__redone", "the recovery asks the server", 20000);
  await ev("startingScan=true;__redone()");
  await until("window.__recovered", "the recovery is over", 20000);
  out.recoveredDuringAStart = await ev("tasksPosted.length");
  await ev("startingScan=false;redo=__redo");
}
async function unanswered(out) {
  await previewEnd();
  await until(ADD_ENABLED, "buttons on", 20000);
  await ev(COUNTDOWN_NEVER_ENDS);
  const f = out.folder, jsons = async () => Object.keys(await ev(SHA_OF_FOLDER_FILES(f))).filter((n) => n.endsWith(".json")).sort();
  await ev(REFUSE_POSTS);
  await ev('__posts="never arrives";st("")');
  await click("add");
  await until('!startingScan&&document.getElementById("rst").textContent', "the start is over", 30000);
  out.neverArrived = { cur: await ev("cur"), files: await jsons(), said: await rst() };
  await quiet();
  await until(ADD_ENABLED, "buttons on again", 20000);
  await ev('__posts="no answer"');
  await click("add");
  await until("!startingScan&&window.__isServerSilent", "the start is over", 30000);
  await until("openScanId===cur&&stripWhoseReviewHandlesItsQueue===cur", "a review open", 30000);
  await quiet();
  out.silent = { cur: await ev("cur"), files: await jsons(), said: await rst() };
  await ev("window.__isServerSilent=0;addButtonShow()");
  await until(ADD_ENABLED, "buttons on again", 20000);
  await ev(`window.__fail=async n=>{if(/preview[23]\\.json$/.test(n))window.__isRecordWritten=1};
    const real=window.fetch;window.fetch=async(u,o)=>{if(window.__isRecordWritten&&String(u)==="/api/tasks"&&o&&o.method==="POST"){
    window.__stripPosted=JSON.parse(o.body).strip;window.__tasksSaidOnce=[{id:98,strip:__stripPosted,kind:"preview",state:"failed",frames:[]}];throw new TypeError("the answer was lost")}
    return real(u,o)}`);
  await click("add");
  await until("!startingScan&&window.__isRecordWritten", "the start is over", 30000);
  await quiet();
  out.endedAlready = { isOpen: await ev("cur===__stripPosted&&openScanId===cur"), files: await jsons() };
}
async function twolibraries(out) {
  await previewEnd();
  await ev(KIT);
  await ev(COUNTDOWN_NEVER_ENDS);
  await pick(3);
  await key("Enter");
  await until("!!cancelCountdown", "frame 3 confirmed");
  await ev("cancelStart()");
  await quiet();
  const f = out.folder;
  await inPage(async (folder, scan) => {
    await __kit.put("lib2/library.json", '{"format": "flextight-library", "schema": 1}\n');
    await __kit.put("lib2/scans/" + folder + "/preview1.json", JSON.stringify(scan) + "\n");
    await __kit.put("lib2/scans/" + folder + "/raw/preview1.dng", 9);
    await __kit.put("lib2/scans/" + folder + "/raw/1_01.dng", 4);
  }, f, V10_SCAN([V10_FRAME(1, { raw: { ...V10_RAW(1, 4), file: "raw/1_01.dng" } })], { proxy: "raw/preview1.dng" }));
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await ev('window.__pick="lib2"');
  await click("oq-choose");
  await until('lib.dir.name==="lib2"&&outReady()', "the second library", 20000);
  out.before = await ev(SHA_OF_FOLDER_FILES(f));
  await ev('dusts[1]=true;scanSave().then(()=>0)');
  out.afterASave = await ev(SHA_OF_FOLDER_FILES(f));
  out.dirsRefused = await ev(`scanDirs(${JSON.stringify(f + ".preview1")}).then(()=>"",e=>e.message)`);
  await ev(`previewWrite(${JSON.stringify(f + ".preview1")}).then(()=>0)`);
  out.afterAPreviewWrite = await ev(SHA_OF_FOLDER_FILES(f));
  await pickHolder("24x217");
  await until('!document.getElementById("scan").disabled', "new scan offered", 20000);
  await click("scan");
  await until("openScanId&&openScanId===cur&&!startingScan&&location.hash.startsWith('#s=')&&location.hash!==" + JSON.stringify("#s=" + f), "the new scan", 30000);
  await previewEnd();
  await scanNowOf("lib2");
  out.afterANewScan = await ev(SHA_OF_FOLDER_FILES(f));
  out.newScanIsSaved = await ev("scanRead(cur).then(r=>r.state)");
}
const scanNowOf = () => ev("scanFlush().then(()=>scanWriteQueues.get(cur)).then(()=>0)");
async function leftpreview(out) {
  const f = out.folder;
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  releaseGatedStream();
  await until('lastQ.tasks.length&&lastQ.tasks.every(t=>t.state==="done")', "the preview ended", 60000);
  await quiet();
  out.scan = await ev(BUTTON("scan"));
  await ev('st("");tasksPosted.length=0;lastQ={...lastQ,tasks:[]}');
  await ev(`startScan(${JSON.stringify(f)},{holder:"24x217",emulsion:"generic-neg",jpeg:false}).then(()=>0)`);
  out.startedAnyway = { said: await ev('document.getElementById("st").textContent'), posted: await ev("tasksPosted.length"),
                        cur: await ev("cur") };
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev("location.hash=" + JSON.stringify("s=" + f));
  await previewOpened(f + ".preview1");
  out.numbers1 = await ev(countsOf);
  await until(ADD_ENABLED, "add scan after the preview is saved", 20000);
  out.detected = !!(await scanNow()).detected;
  const detected = await ev("openScan.detected");
  await ev('openScan.detected=null;openScan.proxy="raw/preview1.dng";addButtonShow()');
  out.stoppedFirst = await ev(BUTTON("add"));
  await ev("openScan.detected=" + JSON.stringify(detected) + ";addButtonShow()");
  await click("add");
  await previewOpened(f + ".preview2");
  out.numbers2 = await ev(countsOf);
}
async function noframes(out) {
  await landAndPick(out);
  await click("scan");
  await until("cur&&openScanId===cur&&!startingScan", "review", 30000);
  await until("lastQ.tasks.length&&lastQ.tasks.every(t=>ended(t.state))&&stripTasksById.size&&" + NOTHING_OPEN, "the preview ended", 90000);
  await until(ADD_ENABLED, "add scan on", 20000);
  await quiet();
  const s = await scanNow();
  out.record = { detected: s.detected, proxy: s.proxy, frames: s.frames.length };
  out.add = await addOncePast(PASSING_REASONS.any);
  out.folder = await ev("location.hash.slice(3)");
  await reload();
  await until("typeof openScanId!=='undefined'&&openScanId&&openScanId===cur&&stripWhoseReviewHandlesItsQueue===cur", "open again", 30000);
  await quiet();
  out.addAfterAReload = await addOncePast(PASSING_REASONS.any);
}
const MARKS = 'Object.keys(sessionStorage).filter(k=>k.startsWith("endedWithNothingToSave:")).length';
const REOPEN = async (f) => {
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await ev("location.hash=" + JSON.stringify("s=" + f));
};
async function scanWith(out, patch) {
  await landAndPick(out);
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev(patch);
  await click("scan");
  await until("cur&&openScanId===cur&&!startingScan", "review", 30000);
  out.folder = await ev("location.hash.slice(3)");
  await until("lastQ.tasks.length&&lastQ.tasks.every(t=>t.state==='done')&&stripTasksById.size&&" + NOTHING_OPEN, "the preview ended", 90000);
  await until("addTarget.isThere", "the folder is read", 30000);
  await quiet();
}
async function passingfailure(out) {
  await scanWith(out, `(()=>{const t=ft.t;ft.t=(op,...a)=>{if(op!=="streamBegin")return t(op,...a);
    ft.t=t;return Promise.reject(new Error("failed once"))}})()`);
  out.failed = { marks: await ev(MARKS), add: await addOncePast(PASSING_REASONS.any) };
  await REOPEN(out.folder);
  await previewOpened(out.folder + ".preview1");
  await until(ADD_ENABLED, "add scan after the preview is saved", 20000);
  out.reopened = { detected: !!(await scanNow()).detected, numbers: await ev(countsOf) };
}
const FIRST_STREAM_SAYS = (message) => `(()=>{const open=SD.open;SD.open=o=>{const td=open(o);SD.open=open;td.msg(${message});return td}})()`;
async function recordsgone(out) {
  await scanWith(out, FIRST_STREAM_SAYS('{ev:"gone",status:410}'));
  await until(ADD_ENABLED, "add scan after a lost preview", 20000);
  out.add = await ev(BUTTON("add"));
}
async function unreadableheader(out) {
  await scanWith(out, FIRST_STREAM_SAYS('{recs:[{t:REC.HEAD,i:0,n:1,b:new TextEncoder().encode("crop=0\\nbits=12\\n").buffer}]}'));
  await until(ADD_ENABLED, "add scan after a lost preview", 20000);
  out.add = await ev(BUTTON("add"));
}
const HOLD_OP = (op, most) => `(()=>{const pm=W.postMessage.bind(W);window.__heldOps=[];let n=0;W.postMessage=(m,t)=>{
  if(m.op===${JSON.stringify(op)}&&n++<${most}){__heldOps.push(()=>pm(m,t));return}return pm(m,t)}})()`;
async function abandonedrun(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev(HOLD_OP("jobText", 2));
  releaseGatedStream();
  await until("__heldOps.length===1", "the first run is at its end", 60000);
  await REOPEN(out.folder);
  await until("__heldOps.length===2", "the second run is at its end", 60000);
  await ev("__heldOps[0]()");
  await sleep(500);
  out.marks = await ev(MARKS);
  await ev("__heldOps[1]()");
  await previewEnd();
  await until(ADD_ENABLED, "add scan after the second run", 20000);
  out.detected = !!(await scanNow()).detected;
}
async function tworuns(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev(COUNT_WORKER_CALLS);
  await ev(HOLD_OP("liveRows", 1));
  releaseGatedStream();
  await until("__heldOps.length===1&&[...stripTasksById.values()].some(j=>j.ending)", "the task ended before its lines were drawn", 60000);
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await ev("location.hash=" + JSON.stringify("s=" + out.folder));
  await until("streamedPreview.live&&streamedPreview.td&&openScanId===cur&&[...stripTasksById.values()].some(j=>j.ending)", "the second run", 30000);
  await ev("__heldOps[0]()");
  await previewEnd();
  await until(ADD_ENABLED, "add scan after the preview is saved", 20000);
  await quiet();
  out.ends = await ev("[__ops.streamEnd||0,__ops.previewDng||0]");
  out.numbers = await ev(countsOf);
}
async function swappedpreview(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev(HOLD_OP("liveRows", 1));
  releaseGatedStream();
  await until("__heldOps.length===1&&[...stripTasksById.values()].some(j=>j.ending)", "the task ended before its lines were drawn", 60000);
  await ev("liveReset();streamStart().then(()=>0)");
  await ev("__heldOps[0]()");
  await previewEnd();
  out.numbers = await ev(countsOf);
}
async function latechunk(out) {
  await ev(`(()=>{const pm=W.postMessage.bind(W);window.__lateChunk=null;W.postMessage=(m,t)=>{
    if(m.op==="liveRows"&&!window.__lateChunk){window.__lateChunk=()=>pm(m,t);return}return pm(m,t)}})()`);
  releaseGatedStream();
  await until("!!window.__lateChunk", "a chunk of the first preview is held", 30000);
  await ev("streamedPreview={begun:0,pend:[],at:0,grid:0,dead:0,live:1,keep:'',id:cur};liveBar=freshLiveBar();frames=[];sel=0;st('')");
  await ev("__lateChunk()");
  await sleep(700);
  out.next = await ev("[liveBar.line,streamedPreview.pend.length,streamedPreview.begun,streamedPreview.dead,frames.length]");
}
async function lateframes(out) {
  await ev(COUNTDOWN_NEVER_ENDS);
  releaseGatedStream();
  await previewEnd();
  await until(ADD_ENABLED, "the first preview has ended", 20000);
  await quiet();
  await ev(`(()=>{const first=streamedPreview;first.framesBefore=new Set();first.oriented.clear();
    orientNewPreviewFrames=n=>new Promise(y=>window.__frameFound=()=>y([{n:n[0],rotate:90}]));
    window.__lateFrameTakenIn=sealed({grid:0,frames:[{...frames[0]}]},first);return 0})()`);
  await until("!!window.__frameFound", "a frame of the first preview is held", 30000);
  await ev("streamedPreview={begun:0,pend:[],at:0,grid:0,dead:0,live:1,keep:'',id:cur};frames=[];turns={};sel=0");
  await ev("__frameFound()");
  await ev("__lateFrameTakenIn");
  await sleep(700);
  out.next = await ev("[frames.length,Object.keys(turns).length,sel]");
}
async function watchfolder(out) {
  await previewEnd();
  const b = await newTabWithOwnSession(), rows = '[...document.querySelectorAll("#jobs tr")].slice(1).map(r=>r.cells[0].textContent)';
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("prompt", "denied", "", b, false);
  await cdp("Page.navigate", { url: R().url + "#s=" + out.folder }, b);
  await until('typeof stripTasksById==="object"&&!ctl()&&(' + rows + ").length", "the watched tasks", 20000, b);
  out.first = await ev("[libReadable(),cur,document.getElementById('crumb').textContent," + rows + "]", b);
  out.buttons = { scan: await ev(BUTTON("scan"), b), add: await ev(BUTTON("add"), b), stop: await ev(BUTTON("stop"), b) };
  await until(ADD_ENABLED, "buttons on", 20000);
  await click("add");
  await until("cur===" + JSON.stringify(out.folder + ".preview2") + "&&(" + rows + ").length", "the watcher follows", 30000, b);
  out.second = await ev(rows, b);
  await previewOpened(out.folder + ".preview2");
}

async function dustpv(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev("pick(1)");
  out.before = await ev("dustOf(1)");
  out.t0 = await ev("performance.now()");
  await ev('document.getElementById("fdust").click()');
  await until('(async()=>dustOf(1)&&!pvDusting.size&&(await ft("previewDusted",1))===1)()', "frame 1 cleaned", 240000)
    .catch(async (e) => { throw new Error(e.message + " err: " + (await ev('pvDustErr.get(1)||""'))); });
  out.on = { box: await ev('toggleOn(document.getElementById("fdust"))'), err: await ev('pvDustErr.get(1)||""'),
             said: await ev('document.getElementById("fds").textContent'), gpu: await ev("dustGpuAdapterName"),
             logged: await ev('logLines.filter((l) => / dust: /.test(l))'), ms: await ev("performance.now()") };
  await until(scanHas("F(1).dust===true"), "dust saved");
  await ev('document.getElementById("fdust").click()');
  await until('(async()=>!dustOf(1)&&!pvDusting.size&&(await ft("previewDusted",1))===0)()', "frame 1 as scanned", 60000);
  await until(scanHas("F(1).dust===false"), "dust off saved");
  out.off = { box: await ev('toggleOn(document.getElementById("fdust"))'), said: await ev('document.getElementById("fds").textContent') };
}
const PANEL_DMAX_TXT = "# scale dark_lines white_lines dark_r dark_g dark_b span_r span_g span_b" +
  " sigma_r sigma_g sigma_b taken\n6300 200 50 300 310 320 12000 12000 12000 3.0 3.0 3.0 2026-12-07\n";
const EST = 'document.getElementById("fest").textContent';
const EST_UNSAID = EST + '="not said yet"';
const EST_IS_A_TIME = "/^\\d+ s$|^\\d+ m \\d\\d s$/.test(" + EST + ")";
const PRESSED = (id) => 'document.getElementById("' + id + '").getAttribute("aria-pressed")==="true"';
const HOLD_EST = '(()=>{const asked=ft.t,held=[];' +
  'ft.t=(op,...a)=>op==="frameEstimate"?new Promise((y)=>held.push(()=>y(asked(op,...a)))):asked(op,...a);' +
  'window.__estRelease=()=>{ft.t=asked;for(const go of held.splice(0))go()}})()';
const COUNT_EST = '(()=>{const asked=ft.t;window.__estAsked=0;' +
  'ft.t=(op,...a)=>{if(op==="frameEstimate")window.__estAsked++;return asked(op,...a)}})()';
const OFF = (id) => 'document.getElementById("' + id + '").disabled';
const PANEL_STATE = "({fast:" + PRESSED("ffast") + ",dmax:" + PRESSED("fdmax") + ",est:" + EST +
  ",switchOff:[" + OFF("ffast") + "," + OFF("fdmax") + "]})";
const PANEL_BOXES = '(()=>{const box=(id)=>{const b=document.getElementById(id).getBoundingClientRect();' +
  "const e=document.getElementById(id);return {left:b.left,right:b.right,width:b.width,top:b.top," +
  'pressed:e.getAttribute("aria-pressed")==="true",fits:e.scrollWidth<=e.clientWidth,font:getComputedStyle(e).fontSize}};' +
  'return Object.assign(Object.fromEntries(["fppi","fprobe","fgap","fdust","fnr"].map((id)=>[id,box(id)])),' +
  '{landingProbeFont:getComputedStyle(document.getElementById("probe")).fontSize})})()';
async function panel(out) {
  out.estMid = await ev("({open: !!pvOpen(), est: " + EST + "})");
  releaseGatedStream();
  await previewEnd();
  await ev('ft("dmaxLoad", ' + JSON.stringify(PANEL_DMAX_TXT) + ")");
  await pick(1);
  await until(EST_IS_A_TIME, "est shown");
  out.dmaxSide = await ev(PANEL_STATE);
  out.boxes = await ev(PANEL_BOXES);
  await ev('document.getElementById("ffast").click()');
  await until(scanHas("F(1).fastest===true"), "fast saved");
  await until(EST_IS_A_TIME + "&&" + EST + "!==" + JSON.stringify(out.dmaxSide.est), "est for fast");
  out.fastSide = await ev(PANEL_STATE);
  await ev('document.getElementById("fdmax").click()');
  await until(scanHas("F(1).fastest===false"), "dmax saved");
  await until(EST + "===" + JSON.stringify(out.dmaxSide.est), "est for dmax again");
  out.backToDmax = await ev(PANEL_STATE);
  await key("Enter");
  await until(decIs(1, "confirmed"), "frame 1 confirmed");
  await pick(1);
  out.locked = await until("started(frame(1))&&" + OFF("ffast") + "&&" + EST_IS_A_TIME + "&&" + PANEL_STATE,
                           "frame 1 started");
  out.afterTheQueue = {};
  for (const n of [2, 1]) {
    await ev(EST_UNSAID);
    await pick(n);
    await until(EST_IS_A_TIME, "est of frame " + n + " once frame 1 is queued", 20000);
    out.afterTheQueue[n] = await ev(PANEL_STATE);
  }
  await pick(2);
  await until(EST_IS_A_TIME, "est of frame 2", 20000);
  out.estOfFrame2 = await ev(EST);
  await ev(HOLD_EST);
  await pick(3);
  out.estWhileAsked = await ev(EST);
  await ev("__estRelease()");
  await until(EST_IS_A_TIME, "est of frame 3 once let go", 20000);
  out.estOnceLetGo = await ev(EST);
  await ev(HOLD_EST);
  await ev("estRedo()");
  await ev("void estSay(2)");
  await ev("__estRelease()");
  await until(EST_IS_A_TIME, "est of frame 3 after one asked for frame 2", 5000).catch(() => null);
  out.estAfterAnotherFramesAsk = await ev(EST);
  await ev(COUNT_EST);
  out.estRedone = {};
  const DMAX_CAL = "(()=>{const u=new Uint16Array(250*666*3);for(let i=0;i<u.length;i++)" +
    "u[i]=(i<200*666*3?400:14000)+(i*7919)%13;return new Uint8Array(u.buffer)})()";
  for (const [what, act] of [["focusMap", "(fm.ok=0,mapBoot())"],
    ["dmax", "dmaxFromFreshScan(" + DMAX_CAL + "," + JSON.stringify("px=666\nx=2\nbin=12\nppi=525\n") + ")"]]) {
    const before = await ev("__estAsked");
    await ev(act);
    await until("__estAsked>" + before, "est redone after " + what, 20000);
    out.estRedone[what] = true;
  }
}
async function landing(out) {
  await outrows(out.outrows = {});
  await look(out.look = {});
}

const MOTOR_POSITIONS_FILE = readFileSync(new URL("../motor_positions/FP00804010.txt", import.meta.url), "utf8");
const MP_SAY = 'document.getElementById("mp-say")';
const pickMotorPositionsFile = text => ev(`(()=>{const input=document.getElementById("mp-file"),picked=new DataTransfer();
  picked.items.add(new File([${JSON.stringify(text)}],"FP00804010.txt",{type:"text/plain"}));
  input.files=picked.files;input.dispatchEvent(new Event("change"))})()`);
const MP_SOURCE = 'document.getElementById("mp-source").textContent';
const FOCUS_TXT_NOW = 'fetch("/api/focus.txt",{headers:H()}).then(r=>r.status===404?null:r.text())';
const answerConfirmWith = yes => ev(`window.confirm=m=>((window.mpAsked=m),${yes})`);
async function motorpositions(out) {
  await until("ctl()", "in control before the setup screen opens");
  await until(MP_SOURCE + '!==""', "the page's first look at the focus curve");
  await ev('document.getElementById("mp-source").textContent=""');
  await ev('location.hash="#settings"');
  await until('!document.getElementById("settings").hidden && document.getElementById("mp-import") && ctl()', "setup screen");
  out.button = await ev('document.getElementById("mp-import").textContent');
  await until(MP_SOURCE + '!==""', "focus curve source");
  out.sourceBefore = await ev(MP_SOURCE);
  await ev('api("/api/focus.txt",{method:"PUT",body:"film = 1468601\\nw = 268105\\nfl = 317836\\np = 0.00034799\\n"}).then(mpReadSource)');
  out.sourceFit = await ev(MP_SOURCE);
  out.warning = await ev('document.getElementById("mp-warn").textContent');
  out.seeded = await ev('api("/api/focusmap",{method:"PUT",body:"24x217 4000 offset -350 3 20261114\\n"})');
  await pickMotorPositionsFile("Hello\n");
  await until(MP_SAY + '.classList.contains("err")', "refusal said", 20000);
  out.refused = await ev(MP_SAY + ".textContent");
  await answerConfirmWith(false);
  await pickMotorPositionsFile(MOTOR_POSITIONS_FILE);
  await until('/cancelled/.test(' + MP_SAY + '.textContent)', "cancel said", 20000);
  out.cancelled = { asked: await ev("window.mpAsked"), said: await ev(MP_SAY + ".textContent"), source: await ev(MP_SOURCE), focusTxt: await ev(FOCUS_TXT_NOW) };
  await answerConfirmWith(true);
  await pickMotorPositionsFile(MOTOR_POSITIONS_FILE);
  await until('/imported/.test(' + MP_SAY + '.textContent)', "import said", 20000);
  out.imported = { said: await ev(MP_SAY + ".textContent"), err: await ev(MP_SAY + '.classList.contains("err")') };
  out.sourceAfter = await ev(MP_SOURCE);
  out.focusmapAfter = await ev('fetch("/api/focusmap",{headers:H()}).then(r=>r.text())');
  out.exportButton = await ev('document.getElementById("mp-export").textContent');
  out.besideTheImport = await ev('document.getElementById("mp-import").nextElementSibling.id+" "+document.getElementById("mp-export").nextElementSibling.id');
  out.seededForExport = await ev('api("/api/focusmap",{method:"PUT",body:"24x217 4000 offset -350 3 20261114\\n24x217 6300 peaks -785/20261124/5/370/312/66000\\n"})');
  out.before = await serverFocusTxtAndMap();
  await ev(`(()=>{window.mpSaved=null;HTMLAnchorElement.prototype.click=function(){const a=this;
    fetch(a.href).then(r=>r.text()).then(text=>{window.mpSaved={name:a.download,text}})}})()`);
  await ev('document.getElementById("mp-export").click()');
  out.exported = await until("window.mpSaved", "export saved", 20000);
  await until('api("/api/focusmap/status").then(s=>!s.dirty)', "the job end stored the focus map", 240000);
  await ev('api("/api/focusmap",{method:"DELETE"})');
  await ev('api("/api/focus.txt",{method:"PUT",body:"film = 1468601\\nw = 268105\\nfl = 317836\\np = 0.00034799\\n"})');
  await ev("window.mpAsked=null");
  await pickMotorPositionsFile(out.exported.text);
  await until('/restored/.test(' + MP_SAY + '.textContent)', "restore said", 20000);
  out.restored = { said: await ev(MP_SAY + ".textContent"), err: await ev(MP_SAY + '.classList.contains("err")'), asked: await ev("window.mpAsked") };
  out.after = await serverFocusTxtAndMap();
  out.afterStatus = await ev('api("/api/focusmap/status")');
}
const serverFocusTxtAndMap = () => ev(`(async()=>({focusTxt:await fetch("/api/focus.txt",{headers:H()}).then(r=>r.text()),
  focusmap:await fetch("/api/focusmap",{headers:H()}).then(r=>r.text())}))()`);

const FAULTY_PIXELS_SHOWN = `(()=>{const text=id=>document.getElementById(id).textContent,rows=id=>[...document.querySelectorAll("#"+id+" .row")].map(row=>row.querySelector("span").textContent);
  return {suggested:rows("fp-suggested"),added:rows("fp-added"),own:text("fp-own"),other:text("fp-other"),when:text("fp-when"),said:text("fp-say"),isError:document.getElementById("fp-say").classList.contains("err"),
    disabled:[...document.querySelectorAll("#fp-set button")].filter(b=>b.disabled).map(b=>b.textContent),
    enabled:[...document.querySelectorAll("#fp-set button")].filter(b=>!b.disabled).map(b=>b.textContent),
    marks:document.querySelectorAll('a[href="#settings"] .fp-mark').length,elementsMadeOfText:document.querySelectorAll("#fp-set img").length}})()`;
const clickInFaultyPixels = label => ev(`document.querySelector('#fp-set [aria-label="${label}"]').click()`);
const addFaultyPixel = (pixel, colours) => ev(`(()=>{document.getElementById("fp-pixel").value=${JSON.stringify(pixel)};
  for(const letter of "rgb")toggleSet(document.getElementById("fp-"+letter),${JSON.stringify(colours)}.includes(letter));document.getElementById("fp-add").click()})()`);
async function faultyPixelsSaid(said) {
  await until(`document.getElementById("fp-say").textContent===${JSON.stringify(said)}`, said, 20000);
  await ev("fpChangesInTurn.then(()=>0)");
}
const FAULTY_TXT_NOW = 'fetch("/api/faulty.txt",{headers:H()}).then(r=>r.status===404?null:r.text())';
const scanOneWindow = (name, h, bin) => ev(`(async()=>{const {id}=await post("/api/tasks",{strip:"dark",kind:"scan",name:"${name}",
  window:{x:5000,y:5000,w:2000,h:${h},ppi:${3460 / bin},bin:${bin}},focus:{offset:0},frames:[1],then:"home",holder:"24x217"});
  const {boot}=await api("/api/tasks");SD.open({strip:"dark",name:"${name}",id,boot,live:1,keep:false});return id})()`);
const NO_SCAN_RUNS = 'lastQ.tasks.length>0 && !fpIsScanRunning() && fpMeasuredCount===0 && !fpIsFolding';
const NO_SCAN_RUNS_AND_THE_LIST_IS_READ = NO_SCAN_RUNS + ' && !document.getElementById("fp-add").disabled';
const KEPT_DARK_LEVELS_BYTES = 'fetch("/api/darklevels",{headers:H()}).then(async r=>r.ok?(await r.arrayBuffer()).byteLength:0)';
async function faultypixels(out) {
  await ev('location.hash="#settings"');
  await until('!document.getElementById("settings").hidden && ctl() && fpState && ' + NO_SCAN_RUNS_AND_THE_LIST_IS_READ, "setup screen after the preview");
  out.empty = await ev(FAULTY_PIXELS_SHOWN);
  await addFaultyPixel("2709", "g");
  await faultyPixelsSaid("Pixel 2709 added.");
  await addFaultyPixel("4630", "rb");
  await faultyPixelsSaid("Pixel 4630 added.");
  out.added = await ev(FAULTY_PIXELS_SHOWN);
  out.addedText = await ev(FAULTY_TXT_NOW);
  await addFaultyPixel("9", "g");
  await until('document.getElementById("fp-say").classList.contains("err")', "refusal", 20000);
  out.refused = await ev(FAULTY_PIXELS_SHOWN);
  await addFaultyPixel("<img src=x>", "g");
  out.notANumber = await ev(FAULTY_PIXELS_SHOWN);
  await clickInFaultyPixels("Remove pixel 4630 red, blue");
  await faultyPixelsSaid("Pixel 4630 removed.");
  out.removed = await ev(FAULTY_PIXELS_SHOWN);
  await scanOneWindow("binned", 1000, 2);
  await until(NO_SCAN_RUNS, "the binned scan's end", 60000);
  out.levelsAfterTheBinnedScan = await ev(KEPT_DARK_LEVELS_BYTES);
  await scanOneWindow("w01", 60000, 1);
  await until('fpIsScanRunning() && document.getElementById("fp-add").disabled', "disabled while a scan runs", 60000);
  out.running = await ev(FAULTY_PIXELS_SHOWN);
  await until("fpMeasuredCount===1", "measured in the scan", 60000);
  out.levelsStoredInTheScan = await ev(KEPT_DARK_LEVELS_BYTES);
  await until(NO_SCAN_RUNS_AND_THE_LIST_IS_READ, "the first scan's end", 120000);
  out.once = await ev(FAULTY_PIXELS_SHOWN);
  out.levelsAfterTheScan = await ev(KEPT_DARK_LEVELS_BYTES);
  await scanOneWindow("w02", 1000, 1);
  await until(NO_SCAN_RUNS + ' && document.querySelector("#fp-suggested .row")', "the suggestion", 120000);
  out.suggested = await ev(FAULTY_PIXELS_SHOWN);
  await clickInFaultyPixels("Ignore pixel 2600 green");
  await faultyPixelsSaid("Pixel 2600 ignored: it is not suggested again.");
  out.ignored = await ev(FAULTY_PIXELS_SHOWN);
  await reload();
  await until('typeof fpState!=="undefined" && fpState', "setup after a reload");
  out.ignoredAfterAReload = await ev(FAULTY_PIXELS_SHOWN);
  await ev('api("/api/faulty.txt",{method:"PUT",body:""}).then(fpRefresh)');
  await clickInFaultyPixels("Add pixel 2600 green");
  await faultyPixelsSaid("Pixel 2600 added.");
  out.suggestionAdded = await ev(FAULTY_PIXELS_SHOWN);
  out.suggestionAddedText = await ev(FAULTY_TXT_NOW);
  await ev('api("/api/faulty.txt",{method:"PUT",body:"2709 g\\n4630 g\\n# scanner ZZ00000001\\n"}).then(fpRefresh)');
  out.ofAnother = await ev(FAULTY_PIXELS_SHOWN);
}
async function nogpu(out) {
  out.scanFile = await ev(SCAN_JSON);
  await previewEnd();
  await onlyFrame1();
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].every(j=>j.closed)', "frame 1 written", 240000);
  await ev(WR_IDLE);
  await scanNow();
  out.files = await ev(LIB_NAMES);
  out.slim = await ev('document.getElementById("rv").classList.contains("slim")');
  out.shown = await ev('Object.fromEntries("pfilm keys fdust fnr fppi ffast fdmax fprobe ok sp live".split(" ").map(i=>[i,document.getElementById(i).offsetParent!==null]))');
  await pick(1);
  out.status = await ev('document.getElementById("rst").textContent');
  out.dustSaid = await ev('document.getElementById("fds").textContent');
  out.kBeforeKey = JSON.stringify(await ev("kOf(sel)"));
  out.cKey = await ev('keyFor("c+")');
  out.resetKey = await ev('keyFor("reset")');
  await key(out.cKey);
  await key(out.resetKey);
  await sleep(500);
  out.kAfterKey = JSON.stringify(await ev("kOf(sel)"));
  out.jpegOnForcedScan = await ev("(openScan.jpeg = true, jpegOn())");
}
async function softgpu(out) {
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('document.getElementById("em").options.length > 0 && canDevelop !== null', "landing");
  out.landingSkip = await landingSkip();
}

async function holderland(out) {
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('document.getElementById("holder").options.length > 2', "holders");
  out.first = await ev(HOLDER_PICKED);
  out.options = await ev('[...document.getElementById("holder").options].map(o=>[o.value,o.textContent])');
  await pickHolder("24x217");
  out.picked = await ev(HOLDER_PICKED);
  await reload();
  await until('document.getElementById("holder").options.length > 2', "holders again");
  out.reloaded = await ev(HOLDER_PICKED);
  out.stored = await ev('Object.keys(localStorage).filter(k=>/holder/i.test(k))');
}
const LANDING_TEXT = 'document.getElementById("landing").textContent';
async function landingasksnoresolution(out) {
  await landAndPick(out);
  out.auto = await ev(LANDING_TEXT);
  await pickHolder("3x6x6");
  await sleep(500);
  out.wide = await ev(LANDING_TEXT);
}
const PICKER = '(()=>{const s=document.getElementById("fppi");return {offered:[...s.options].map(o=>+o.value),' +
  'shown:s.selectedOptions[0].textContent,title:s.title,disabled:s.disabled}})()';
const pickFramePpi = ppi => ev('(()=>{const s=document.getElementById("fppi");s.value="' + ppi + '";s.dispatchEvent(new Event("change"))})()');
async function frameresolution(out) {
  await landAndPick(out);
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  await until("frames.length >= 1 && sel === 1", "first frame", 60000);
  out.whilePreviewing = { live: await ev("!!pvOpen()"), picker: await ev(PICKER) };
  releaseGatedStream();
  await until("!pvOpen() && scanHasPageJob && frames.length >= 2", "preview end", 90000);
  await editSettled();
  out.start = { picker: await ev(PICKER), scan: await scanNow(), remembered: await ev('ls("ppi")') };
  await pick(2);
  await pickFramePpi(1730);
  await until('ls("ppi") === "1730"', "the pick remembered");
  await editSettled();
  out.picked = { frame2: await ev(PICKER), scan: await scanNow() };
  await pick(1);
  out.picked.frame1 = await ev(PICKER);
  await ev("(framePpiOverride[1]=8000,frameCtrls(1))");
  out.unscannable = await ev(PICKER);
  await key("Enter");
  await until('/does not scan/.test(document.getElementById("rst").textContent)', "refused");
  out.refusal = await ev('document.getElementById("rst").textContent');
  out.countdown = await ev("!!cancelCountdown");
  await ev('frameResolutionsRead("no-such-holder").then(()=>frameCtrls(1))');
  out.unread = { picker: await ev(PICKER), px: await ev("pxOf(2)"), said: await ev('document.getElementById("rst").textContent') };
  out.measured = await ev('dmaxSaid({dmax:3,dmax_scale:6300,dmax_taken:"2026-11-16"})');
  out.tasksPosted = await ev("tasksPosted");
}
async function dmaxoff(out) {
  await landAndPick(out);
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  await until("frames.length >= 1 && sel === 1", "first frame", 60000);
  releaseGatedStream();
  await until("!pvOpen() && scanHasPageJob && frames.length >= 2", "preview end", 90000);
  await editSettled();
  await pick(1);
  await pickFramePpi(1220);
  await until('ls("ppi") === "1220"', "the pick remembered");
  await editSettled();
  out.at1220 = await ev(PANEL_STATE);
  out.scan = await scanNow();
  await pickFramePpi(1730);
  await until('ls("ppi") === "1730"', "the pick moved away");
  await editSettled();
  out.back = await ev(PANEL_STATE);
  out.scan2 = await scanNow();
}
async function dmaxoffstart(out) {
  await landAndPick(out);
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  await until("frames.length >= 1 && sel === 1", "first frame", 60000);
  releaseGatedStream();
  await until("!pvOpen() && scanHasPageJob && frames.length >= 2", "preview end", 90000);
  await editSettled();
  await pick(2);
  out.atstart = await ev(PANEL_STATE);
  out.scan = await scanNow();
}
async function wideframe(out) {
  await landAndPick(out);
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  out.strip = await ev("cur");
  out.folder = await ev("location.hash.slice(3)");
  await until('typeof liveBar === "object" && liveBar.line > 0 && !pvOpen()', "preview end", 90000);
  const [width, height] = await ev('(()=>{const c=document.getElementById("live");return [c.width,c.height]})()');
  await until("frames.length === 3 && sel === 1", "three frames detected, the first picked");
  out.detected = await ev("frames.map(f=>f.n)");
  await pick(3);
  const long = Math.round(width * 0.1);
  await ev("crop(frame(3),{x:" + (width - long) + ",y:0,w:" + long + ",h:" + height + "})");
  await until("frame(3).h === " + height, "frame 3 as wide as the holder and ending at its end");
  await editSettled();
  await ev("countdownMs=300");
  await key("Enter");
  await until(decIs(3, "confirmed"), "frame 3 confirmed");
  await until('[...stripTasksById.values()].some(j=>j.kind==="scan"&&j.srv==="done")', "scanned", 120000);
  out.scanTasks = await ev('[...stripTasksById.values()].filter(j=>j.kind==="scan").map(j=>({body:j.body,srv:j.srv}))');
  out.scanFile = await ev(SCAN_NOW);
  out.said = await ev('document.getElementById("rst").textContent');
  out.tasksPosted = await ev("tasksPosted");
  out.log = await ev('logLines.join("\\n")');
}
async function oldserver(out) {
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('/older/.test(document.getElementById("st").textContent) && document.getElementById("holder").disabled', "too old said");
  await sleep(1000);
  out.said = await ev('document.getElementById("st").textContent');
  out.err = await ev('document.getElementById("st").classList.contains("err")');
  out.holder = await ev(HOLDER_PICKED);
}
async function oldserverreview(out) {
  await cdp("Page.navigate", { url: R().url + "#s=2026-12-21_001" }, R().sid);
  await until('/older/.test(document.getElementById("rst").textContent)', "too old said in the review");
  await sleep(1500);
  out.said = await ev('document.getElementById("rst").textContent');
  out.err = await ev('document.getElementById("rst").classList.contains("err")');
}
async function oldpreview(out) {
  await landAndPick(out);
  await ev('document.getElementById("scan").click()');
  await until('/older/.test(document.getElementById("st").textContent)', "too old said");
  out.said = await ev('document.getElementById("st").textContent');
  out.err = await ev('document.getElementById("st").classList.contains("err")');
}
async function holderrefused(out) {
  await landAndPick(out);
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  await until('[...stripTasksById.values()].some(j=>j.kind==="preview"&&j.srv==="failed")', "preview refused", 60000);
  await sleep(1500);
  out.said = await ev('document.getElementById("rst").textContent');
  out.err = await ev('document.getElementById("rst").classList.contains("err")');
  out.log = await ev('logLines.join("\\n")');
  out.tasksPosted = await ev("tasksPosted");
}
async function againMode(out) {
  releaseGatedStream();
  await again(out);
  out.scanFile = await scanNow();
  out.tasksPosted = await ev("tasksPosted");
}
async function oldscan(out) {
  await previewEnd();
  await ev('(()=>{const w0=SD.whole;SD.whole=async(...a)=>{const r=await w0(...a);if(r.p)r.p.head=r.p.head.replace(/^holder=.*\\n/m,"");return r}})()');
  await ev('(async()=>{openScan.holder={choice:"24x217",type:null,code:null,note:""};await scanSave()})()');
  await until(scanHas('s.holder.type===null'), "the scan made old");
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden', "landing");
  await ev('location.hash="s="+encodeURIComponent(' + JSON.stringify(out.strip) + ')');
  await until('cur && openScanId === cur && frames.length === 6 && pvImg && drawnFrameMarks.length === 6', "reopened", 30000);
  out.holderGiven = await ev("holderOf()");
  out.nf = await ev("frames.length");
  out.planned = await ev("frames.filter(f=>f.ppi>0).length");
  out.said = await ev('document.getElementById("rst").textContent');
  out.err = await ev('document.getElementById("rst").classList.contains("err")');
}
const HOLD_THE_SAVE_OF = (n) => `window.__fail=async n=>{if(n.endsWith("/1_0${n}.dng"))await new Promise(()=>{})}`;
async function strandedsave(out) {
  const f = out.folder, id = f + ".preview1";
  await previewEnd();
  const scanFrameThenReloadBeforeItIsSaved = async (n) => {
    await ev(HOLD_THE_SAVE_OF(n));
    await ev("countdownMs=300");
    await confirmFrame(n);
    await until("writersByWindowTask.size&&lastQ.tasks.every(t=>ended(t.state))&&" +
      `SD.wholes(${JSON.stringify(id)}).then(w=>w.some(x=>x[0].startsWith("w0${n}")))`, "frame " + n + " scanned, not saved", 120000);
    await quiet();
    await ev('location.hash=""');
    await until(LANDING_SHOWN, "landing");
    await reload();
    await until('typeof outReady==="function"&&outReady()&&' + LANDING_SHOWN, "the Scan screen again", 30000);
    await ev(KEEP_THE_TASKS_POSTED);
    await quiet();
    await ev(`st("");startScan(${JSON.stringify(f)},{holder:"24x217",emulsion:"generic-neg",jpeg:false}).then(()=>0)`);
    return { said: await ev(SAID_ON_THE_SCAN_SCREEN), posted: await ev("tasksPosted.length") };
  };
  out.started = await scanFrameThenReloadBeforeItIsSaved(1);
  await ev("location.hash=" + JSON.stringify("s=" + f));
  await until("framesWithDngInLibrary.includes(1)&&openScanId===" + JSON.stringify(id), "frame 1 written after all", 60000);
  await ev(WR_IDLE);
  await until(ADD_ENABLED, "add scan in the review", 20000);
  out.raw1 = (await scanNow()).frames.find((x) => x.n === 1).raw;
  out.startedAgain = await scanFrameThenReloadBeforeItIsSaved(2);
  await ev('window.__fail=async n=>{if(/1_02\\.dng$/.test(n))throw new Error("no room")}');
  await ev("location.hash=" + JSON.stringify("s=" + f));
  await until('/frame 2: .*nothing kept/.test(' + QSW + ")", "frame 2 cannot be saved", 60000);
  await until(ADD_ENABLED, "add scan although frame 2 cannot be saved", 20000);
  await click("add");
  await previewOpened(f + ".preview2");
  out.numbers2 = await ev(countsOf);
}
const TAKE_OVER = async (s) => {
  await ev("window.confirm=()=>true", s);
  await until('!document.getElementById("vw").hidden', "Take over offered", 20000, s);
  await click("tko", s);
  await until("ctl()", "in control", 30000, s);
};
const NEW_SCAN_IS_PREVIEWED = "cur&&openScanId===cur&&!startingScan&&!pvOpen()&&frames.length===6&&" + "scanHasPageJob";
async function secondDeviceScansOtherFilmAfterFrame1(out, openTheSecondLibrary = async () => {}) {
  await frame1ScannedThenFrame2AtTheGate();
  await until("framesWithDngInLibrary.includes(1)&&" + NOTHING_OPEN, "frame 1 written", 120000);
  await ev(WR_IDLE);
  await quiet();
  holdNextStreamAtGate();
  await confirmFrame(2);
  await until("/frame 2: saving [1-9]\\d* %/.test(" + QSW + ")", "frame 2 partly written", 120000);
  await confirmFrame(3);
  await until('jobOf(3)&&jobOf(3).state==="queued"', "frame 3 queued", 20000);
  await quiet();
  const b = await newTabWithOwnSession();
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", b, false);
  await cdp("Page.navigate", { url: R().url }, b);
  await until('typeof outReady==="function"&&outReady()&&document.getElementById("holder").options.length>1&&!ctl()', "the second device's Scan screen", 30000, b);
  await TAKE_OVER(b);
  releaseGatedStream();
  await until("!ctl()&&/took over/.test(document.getElementById('rst').textContent)", "the first device only watches", 30000);
  await quiet();
  out.addWhileWatching = await ev(BUTTON("add"));
  await openTheSecondLibrary(b);
  await newScanWithoutKnowingF(b);
  out.decisions = await ev(DECISIONS_IN(out.folder));
  await ev("tasksPosted.length=0;countdownMs=1");
  await TAKE_OVER(R().sid);
  await until("openScanId===" + JSON.stringify(out.folder + ".preview1") + "&&stripWhoseReviewHandlesItsQueue===cur&&frames.length===6", "F open again", 60000);
  await quiet();
  out.posted = await ev("tasksPosted.map(t=>[t.kind,t.frames])");
  return b;
}
async function newScanWithoutKnowingF(s) {
  await until("lastQ.tasks.every(t=>ended(t.state))&&" + LANDING_SHOWN, "the scanner is free", 30000, s);
  await sleep(1000);
  await ev('ls("last","");document.getElementById("holder").value="24x217"', s);
  await until('!document.getElementById("scan").disabled', "new scan offered", 20000, s);
  await click("scan", s);
  await until(NEW_SCAN_IS_PREVIEWED, "a new scan of other film", 90000, s);
}
const COPY_THE_LIBRARY_TO_LIB2 = `(async()=>{const root=await navigator.storage.getDirectory(),
  copy=async(from,to)=>{for await(const [n,h] of from.entries())
    if(h.kind==="directory")await copy(h,await to.getDirectoryHandle(n,{create:true}));
    else{const w=await (await to.getFileHandle(n,{create:true})).createWritable();await w.write(await h.getFile());await w.close()}};
  await copy(await root.getDirectoryHandle("lib"),await root.getDirectoryHandle("lib2",{create:true}))})()`;
async function takeoverlibraries(out) {
  await secondDeviceScansOtherFilmAfterFrame1(out, async (b) => {
    await ev(COPY_THE_LIBRARY_TO_LIB2, b);
    await ev('window.__pick="lib2"', b);
    await click("oq-choose", b);
    await until('lib.dir.name==="lib2"&&outReady()', "the second device's own library", 20000, b);
  });
  out.said = await rst();
  out.decisionsAfterwards = await ev(DECISIONS_IN(out.folder));
}
async function olderrecent(out) {
  const older = "2020-01-01_001";
  await previewEnd();
  await until(ADD_ENABLED, "the preview is saved", 20000);
  const scan = await scanNow();
  scan.frames.find((x) => x.n === 2).decision = "confirmed";
  await ev(KIT);
  await inPage((at, scan) => __kit.put("lib/scans/" + at + "/preview1.json", JSON.stringify(scan)), older, scan);
  await ev("tasksPosted.length=0;countdownMs=1;location.hash=" + JSON.stringify("s=" + older));
  await until("openScanId===" + JSON.stringify(older + ".preview1") + "&&stripWhoseReviewHandlesItsQueue===cur", "the older scan open", 30000);
  await quiet();
  out.posted = await ev("tasksPosted.map(t=>[t.kind,t.strip])");
  out.decision2 = (await ev(DECISIONS_IN(older)))[2];
}
async function reloadmidscan(out) {
  await previewEnd();
  await ev("countdownMs=300");
  await confirmFrame(2);
  await until("jobOf(2)", "frame 2 asked for", 20000);
  await confirmFrame(3);
  await until('jobOf(3)&&jobOf(3).state==="queued"', "frame 3 queued", 20000);
  await ev("scanSave()");
  await until("/frame 2: saving [1-9]\\d* %/.test(" + QSW + ")", "frame 2 partly written", 120000);
  await reload();
  releaseGatedStream();
  await until("[2,3].every(n=>framesWithDngInLibrary.includes(n))&&" + NOTHING_OPEN, "both frames written after the reload", 120000);
  await ev(WR_IDLE);
  out.decisions = (await scanNow()).frames.map((x) => [x.decision, !!x.raw]);
}
async function takeoverleft(out) {
  const f = out.folder, id = f + ".preview1", a = R().sid,
    b = await secondDeviceScansOtherFilmAfterFrame1(out);
  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(4);
  await until(decIs(4, "confirmed"), "frame 4 confirmed");
  await until("!!cancelCountdown", "frame 4 about to start");
  await ev("cancelStart()");
  await quiet();
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await TAKE_OVER(b);
  await until("!ctl()", "the first device only watches again", 30000);
  await ev("(" + (async (id, raw) => {
    const { scan } = await scanRead(id);
    scan.frames.find((x) => x.n === 4).decision = "pending";
    Object.assign(scan.frames.find((x) => x.n === 5), { decision: "confirmed", raw });
    await scanWrite(id, scan);
  }).toString() + `)(${JSON.stringify(id)},${JSON.stringify({ ...V10_RAW(5, 4), file: "raw/1_05.dng" })})`, b);
  const written = await ev(RECORD_OF(f, "preview1.json"));
  await TAKE_OVER(a);
  await newScanWithoutKnowingF(a);
  out.isLeftAsTheOtherDeviceWroteIt = (await ev(RECORD_OF(f, "preview1.json"))) === written;
}
async function leftforanother(out) {
  const f = out.folder, id = f + ".preview1";
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(2);
  await until(decIs(2, "confirmed"), "frame 2 confirmed");
  await until("!!cancelCountdown", "frame 2 about to start");
  await ev("cancelStart()");
  await quiet();
  await ev(KIT);
  await inPage((scan) => __kit.put("lib/scans/G/preview1.json", JSON.stringify(scan)),
    V10_SCAN([V10_FRAME(1, { decision: "skipped" })], { holder: { choice: "24x217", type: "24x217", code: "0A1F", note: "" } }));
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await ev('location.hash="s=G"');
  await until('openScanId==="G.preview1"&&' + ADD_ENABLED, "G open", 30000);
  await pressScanOnTheScanScreen();
  await until('cur!=="G.preview1"&&' + NEW_SCAN_IS_PREVIEWED, "the new scan", 90000);
  await quiet();
  out.decision2 = (await ev(DECISIONS_IN(f)))[2];
  await ev(`SD.remove(${JSON.stringify(id)},"strip")`);
  await until(`SD.list(${JSON.stringify(id)}).then(l=>!l.some(x=>x[0]==="strip"))`, "F's preview is gone from the browser", 20000);
  await ev("tasksPosted.length=0;countdownMs=1;location.hash=" + JSON.stringify("s=" + f));
  await until("openScanId===" + JSON.stringify(id) + "&&stripWhoseReviewHandlesItsQueue===cur", "F open again", 30000);
  await quiet();
  out.posted = await ev("tasksPosted.map(t=>[t.kind,t.strip])");
}
async function newerunread(out) {
  await openPlantedLibrary();
  await inPage(async (scan) => {
    for (const n of [1, 2, 3]) await __kit.put("lib/scans/L/preview" + n + ".json", JSON.stringify(scan));
    await libPick();
    ls("last", "L");
  }, V10_SCAN([V10_FRAME(1)]));
  await ev(`(()=>{const p=FileSystemFileHandle.prototype,get=p.getFile;window.__readable=()=>{p.getFile=get};
    p.getFile=function(){return /^preview[23]\\.json$/.test(this.name)?Promise.reject(new DOMException("changed","NotReadableError")):get.call(this)}})()`);
  await until('document.getElementById("holder").options.length>1&&!document.getElementById("scan").disabled', "new scan offered", 30000);
  await pickHolder("24x217");
  await ev(COUNTDOWN_NEVER_ENDS);
  await click("scan");
  await until(NEW_SCAN_IS_PREVIEWED, "the new scan", 90000);
  out.remembered = JSON.parse(await ev('ls("undecideOnceOpened")||"[]"')).sort();
  out.decision1 = (await ev(DECISIONS_IN("L")))[1];
  await ev("__readable();location.hash='s=L'");
  await until('openScanId==="L.preview3"&&stripWhoseReviewHandlesItsQueue===cur', "preview 3 open", 30000);
  out.decision3 = (await ev(DECISIONS_IN("L", "preview3.json")))[1];
}
const REFUSE_THE_TASK_LIST = `(()=>{const f0=window.fetch;window.__isListRefused=1;window.__listsRefused=0;window.fetch=async(u,o)=>{
  if(window.__isListRefused&&String(u)==="/api/tasks"&&!(o&&o.method)){window.__listsRefused++;throw new TypeError("no answer")}
  return f0(u,o)}})()`;
async function tasksunread(out) {
  const f = out.folder, id = f + ".preview1";
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(2);
  await until("!!cancelCountdown", "frame 2 about to start");
  await ev("cancelStart()");
  await quiet();
  const reloadWithoutATaskList = async () => {
    const added = [];
    for (const source of [KEEP_THE_TASKS_POSTED, REFUSE_THE_TASK_LIST])
      added.push((await cdp("Page.addScriptToEvaluateOnNewDocument", { source }, R().sid)).identifier);
    await reload();
    for (const identifier of added) await cdp("Page.removeScriptToEvaluateOnNewDocument", { identifier }, R().sid);
    await until("typeof countdownMs!=='undefined'", "the review's code", 20000);
    await ev("countdownMs=1");
    await until("__listsRefused>0&&openScanId===" + JSON.stringify(id) + "&&stripWhoseReviewHandlesItsQueue===cur", "F open without a task list", 30000);
    await quiet();
    return { posted: await ev("tasksPosted.map(t=>[t.kind,t.frames])"), decision2: (await ev(DECISIONS_IN(f)))[2], said: await rst() };
  };
  out.unread = await reloadWithoutATaskList();
  await ev("__isListRefused=0");
  await until("framesWithDngInLibrary.includes(2)&&" + NOTHING_OPEN, "frame 2 goes on once the list is read", 120000);
  await ev(WR_IDLE);
  out.afterwards = (await ev(DECISIONS_IN(f)))[2];
  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(3);
  await until("!!cancelCountdown", "frame 3 about to start");
  await ev("cancelStart()");
  await quiet();
  await ev(`SD.remove(${JSON.stringify(id)},"strip")`);
  await until(`SD.list(${JSON.stringify(id)}).then(l=>!l.some(x=>x[0]==="strip"))`, "the preview is gone from the browser", 20000);
  out.withoutItsPreview = await reloadWithoutATaskList();
  await ev(`(()=>{const f0=window.fetch;window.fetch=async(u,o)=>String(u)==="/api/tasks"&&!(o&&o.method)&&!__isListRefused
    ?new Response(JSON.stringify({...lastQ,tasks:[...lastQ.tasks,{id:99999,strip:"elsewhere.preview1",kind:"preview",state:"done",frames:[]}]})):f0(u,o)})()`);
  await ev("__isListRefused=0");
  await until('/another film/.test(document.getElementById("rst").textContent)', "other film said once the list is read", 60000);
  await quiet();
  out.otherFilm = { posted: await ev("tasksPosted.length"), decision3: (await ev(DECISIONS_IN(f)))[3] };
}
async function takenwhileopening(out) {
  const f = out.folder, id = f + ".preview1";
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(2);
  await until("!!cancelCountdown", "frame 2 about to start");
  await ev("cancelStart()");
  await quiet();
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await ev(`keepToUndecideOnceOpened(${JSON.stringify(id)});window.__develop=developAsk;
    developAsk=()=>new Promise(y=>{window.__answerDevelop=()=>__develop().then(y)});0`);
  await ev("location.hash=" + JSON.stringify("s=" + f));
  await until("!!window.__answerDevelop", "F is being opened", 30000);
  const written = await ev(RECORD_OF(f, "preview1.json"));
  const b = await newTabWithOwnSession();
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", b, false);
  await cdp("Page.navigate", { url: R().url }, b);
  await until('document.getElementById("holder").options.length>1&&!ctl()', "the second device's Scan screen", 30000, b);
  await TAKE_OVER(b);
  await until("!ctl()", "the first device only watches", 30000);
  await ev("developAsk=__develop;__answerDevelop()");
  await quiet();
  out.isLeftAsItWas = (await ev(RECORD_OF(f, "preview1.json"))) === written;
}
async function takeoversaving(out) {
  const f = out.folder, id = f + ".preview1";
  await previewEnd();
  await ev('window.__savingEnds=new Promise(y=>window.__endSaving=y);window.__fail=async n=>{if(n.endsWith("/1_02.dng"))await __savingEnds};countdownMs=300');
  await confirmFrame(2);
  const FRAME_2_IS_IN_THE_BROWSER = `SD.wholes(${JSON.stringify(id)}).then(w=>w.some(x=>x[0].startsWith("w02")))`;
  await until("writersByWindowTask.size&&lastQ.tasks.every(t=>ended(t.state))&&" + FRAME_2_IS_IN_THE_BROWSER, "frame 2 scanned, not saved", 120000);
  await quiet();
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  const b = await newTabWithOwnSession();
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", b, false);
  await cdp("Page.navigate", { url: R().url }, b);
  await until('document.getElementById("holder").options.length>1&&!ctl()', "the second device's Scan screen", 30000, b);
  await TAKE_OVER(b);
  await until("!ctl()&&!openScan", "the first device only watches", 30000);
  await ev("__endSaving()");
  await ev(WR_IDLE);
  await quiet();
  out.isKeptInTheBrowser = await ev(FRAME_2_IS_IN_THE_BROWSER);
  await TAKE_OVER(R().sid);
  await ev("location.hash=" + JSON.stringify("s=" + f));
  await until("openScanId===" + JSON.stringify(id) + "&&stripWhoseReviewHandlesItsQueue===cur", "F open again", 60000);
  await quiet();
  await ev(WR_IDLE);
  out.raw2 = (await scanNow()).frames.find((x) => x.n === 2).raw;
}
async function readonlyscan(out) {
  const f = out.folder, id = f + ".preview1";
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(2);
  await until("!!cancelCountdown", "frame 2 about to start");
  await ev("cancelStart()");
  await quiet();
  await ev(KIT);
  await inPage((scan) => __kit.put("lib/scans/G/preview1.json", JSON.stringify(scan)),
    V10_SCAN([V10_FRAME(1, { decision: "skipped" })], { holder: { choice: "24x217", type: "24x217", code: "0A1F", note: "" } }));
  await ev('location.hash="s=G"');
  await until('openScanId==="G.preview1"&&' + ADD_ENABLED, "G open", 30000);
  await quiet();
  await ev(`window.__fail=async n=>{if(n.endsWith(${JSON.stringify(f + "/preview1.json")}))throw new DOMException("read-only","NoModificationAllowedError")};st("")`);
  await pressScanOnTheScanScreen();
  await until(SCAN_CLICK_IS_OVER, "the start is over", 90000);
  out.isStarted = await ev('!!cur&&cur!=="G.preview1"');
  out.said = await rst();
  out.remembered = JSON.parse(await ev('ls("undecideOnceOpened")||"[]"'));
}
const HOLD_READS_OF_FOLDER = (name) => `(()=>{const D=FileSystemDirectoryHandle.prototype,get=D.getDirectoryHandle;window.__isHeld=0;
  D.getDirectoryHandle=async function(n,o){if(n===${JSON.stringify(name)}){window.__isHeld=1;await new Promise(y=>window.__letRead=y)}return get.call(this,n,o)};
  window.__readFreely=()=>{D.getDirectoryHandle=get;__letRead()}})()`;
async function addbuttons(out) {
  await openPlantedLibrary();
  const longest = "y".repeat(54), tooLong = "x".repeat(55);
  await inPage(async (folders, scan) => {
    for (const folder of folders) await __kit.put("lib/scans/" + folder + "/preview1.json", JSON.stringify(scan));
    await libPick();
  }, ["A", "B", "My film", longest, tooLong], V10_SCAN([V10_FRAME(1, { decision: "skipped" })]));
  const openIn = async (folder) => {
      await ev("location.hash=" + JSON.stringify("s=" + encodeURIComponent(folder)));
      await until(`openScanId===${JSON.stringify(folder + ".preview1")}&&stripWhoseReviewHandlesItsQueue===cur&&addTarget.folder===${JSON.stringify(folder)}`, folder + " open", 30000);
    },
    buttonFor = async (folder) => (await openIn(folder), addOncePast(PASSING_REASONS.any));
  out.named = { longest: await buttonFor(longest), tooLong: await buttonFor(tooLong), spaced: await buttonFor("My film") };
  await ev('st("");tasksPosted.length=0;startScan("My film",{holder:"24x217",emulsion:"generic-neg",jpeg:false}).then(()=>0)');
  out.startedAnyway = { said: await rst(), posted: await ev("tasksPosted.length"),
                        files: Object.keys(await ev(SHA_OF_FOLDER_FILES("My film"))) };
  await openIn("B");
  await ev(HOLD_READS_OF_FOLDER(tooLong));
  await ev(`window.__late=addTargetRead(${JSON.stringify(tooLong)});0`);
  await until("__isHeld", "the other folder is being read", 20000);
  await ev('addTargetRead("B")');
  await ev("__readFreely();__late.then(()=>0)");
  out.afterALateAnswer = await addOncePast(PASSING_REASONS.any);
  await ev('st("");' + HOLD_READS_OF_FOLDER("B"));
  await click("add");
  await until("__isHeld", "B is being read", 20000);
  out.saidWhileItReads = await rst();
  await ev(COUNTDOWN_NEVER_ENDS + ";__readFreely()");
  await previewOpened("B.preview2");
  out.saidAfterwards = await rst();
}
const HEADER = `(()=>{const h=document.querySelector("header"),links=[...h.querySelectorAll("a")],add=document.getElementById("add"),
  look=e=>{const c=getComputedStyle(e);return [c.fontFamily,c.fontSize,c.fontWeight,c.lineHeight,c.color,c.textDecorationLine,c.textTransform,c.borderTopWidth,c.boxShadow,c.backgroundImage]},
  at=e=>{const r=document.createRange();r.selectNodeContents(e);return Math.round(r.getBoundingClientRect().top)};
  const height=()=>h.getBoundingClientRect().height,withAdd=height(),look1=look(add),row=[links[0],add,links[1]].map(at);
  add.hidden=true;const withoutAdd=height();add.hidden=false;
  return {words:[...h.children].filter(e=>e.checkVisibility()&&/^(A|BUTTON)$/.test(e.tagName)).map(e=>e.textContent),look:look1,linkLook:look(links[0]),row,withAdd,withoutAdd,
    isClipped:document.documentElement.scrollWidth>document.documentElement.clientWidth}})()`;
async function scanscreen(out) {
  await openPlantedLibrary();
  out.goes = await ev('getComputedStyle(document.querySelector(".go")).fontSize+" "+document.querySelector(".goes").children.length');
  out.withoutALibrary = await ev(BUTTON("scan"));
  await inPage(async (scan) => {
    await __kit.put("lib/scans/A/preview1.json", JSON.stringify(scan));
    await libPick();
  }, V10_SCAN([V10_FRAME(1, { decision: "skipped" })], { holder: { choice: "24x217", type: "24x217", code: "0A1F", note: "" } }));
  const scanSays = async () => {
    await ev('st("")');
    const whilePressed = await ev(`(document.getElementById("scan").click(),${BUTTON("scan")})`);
    await until(SCAN_CLICK_IS_OVER, "the press is over", 20000);
    return { whilePressed, said: await ev(SAID_ON_THE_SCAN_SCREEN), isError: await ev('document.getElementById("st").classList.contains("err")'), after: await ev(BUTTON("scan")) };
  };
  await until('outReady()&&document.getElementById("holder").options.length>1', "the holders", 30000);
  out.idle = await ev(BUTTON("scan"));
  await ev("tasksPosted.length=0;window.__token=sessionToken;sessionToken=''");
  out.withoutControl = await scanSays();
  await ev("sessionToken=__token;window.__holders=[...document.getElementById('holder').options];document.getElementById('holder').replaceChildren(new Option('the holders are gone',''))");
  out.withoutAHolder = await scanSays();
  await ev("document.getElementById('holder').replaceChildren(...__holders)");
  await pickHolder("24x217");
  await ev("window.__work=new Promise(y=>window.__workEnds=y);untilDone(__work,SAVING);0");
  out.whileSaving = await scanSays();
  await ev("__workEnds()");
  const id = await ev(POST_A_SCAN_OF("zz-block", [1]));
  await until(`lastQ.tasks.some(t=>t.id===${id}&&t.state==="waiting")`, "another scan holds the scanner", 20000);
  out.whileBusy = await scanSays();
  out.posted = await ev("tasksPosted.filter(t=>t.kind==='preview').length");
  out.addShown = { scan: await ev(SHOWN("add")) };
  for (const [screen, hash, isThere] of [["library", "lib", VW_DRAWN(1)], ["settings", "settings", '!document.getElementById("settings").hidden'],
    ["review", "s=A", 'openScanId==="A.preview1"&&stripWhoseReviewHandlesItsQueue===cur']]) {
    await ev("location.hash=" + JSON.stringify(hash));
    await until(isThere, screen, 30000);
    out.addShown[screen] = await ev(SHOWN("add"));
  }
  await until("addTarget.isThere", "the folder is read", 20000);
  out.addWhileBusy = await ev(BUTTON("add"));
  await ev(`api("/api/tasks/${id}",{method:"DELETE"}).then(()=>0)`);
  await until(ADD_ENABLED, "add scan once the scanner is free", 20000);
  out.add = await ev(BUTTON("add"));
  out.newScans = await ev('[...document.querySelectorAll("a,button")].filter(e=>e.checkVisibility()&&/^new scan$/i.test(e.textContent.trim())).length');
  out.header = {};
  for (const width of [1920, 1280, 1000, 390]) {
    await cdp("Emulation.setDeviceMetricsOverride", { width, height: 900, deviceScaleFactor: 2, mobile: false }, R().sid);
    out.header[width] = await ev(HEADER);
  }
  await cdp("Emulation.clearDeviceMetricsOverride", {}, R().sid);
  await inPage((scan) => __kit.put("lib/scans/B/preview1.json", JSON.stringify(scan)),
    V10_SCAN([V10_FRAME(1, { raw: { ...V10_RAW(1, 4), file: "raw/1_01.dng" } })], { holder: { choice: "24x217", type: "24x217", code: "0A1F", note: "" } }));
  await ev('tasksPosted.length=0;location.hash="lib"');
  await until(VW_DRAWN(2), "the library with B", 30000);
  await ev('edOpen("B.preview1",1)');
  await until('document.body.classList.contains("rvon")&&document.getElementById("ed-title").textContent.startsWith("B")', "the editor on B", 30000);
  out.editorTitle = await ev('document.getElementById("ed-title").textContent');
  const pressAnyway = '(()=>{const b=document.getElementById("add");b.disabled=false;b.click();return addScanFromReview()})()';
  out.inTheEditor = { isShown: await ev(SHOWN("add")) };
  await ev(pressAnyway);
  await quiet();
  Object.assign(out.inTheEditor, { posted: await ev("tasksPosted.length"), filesOfA: await ev('__kit.texts("lib/scans/A").then(Object.keys)'), hash: await ev("location.hash") });
  await ev('location.hash="s=A"');
  await until(ADD_ENABLED + "&&addTarget.isThere&&" + SHOWN("add"), "A open again", 30000);
  out.whileBOpens = await ev(`(()=>{location.hash="s=B";const said=whyAddScanIsOff();${pressAnyway};return [said,startingScan]})()`);
  await until('openScanId==="B.preview1"&&stripWhoseReviewHandlesItsQueue===cur', "B open", 30000);
  await quiet();
  out.postedWhileBOpens = await ev("tasksPosted.length");
}
const MODES = { wideframe, landingasksnoresolution, frameresolution, dmaxoff, dmaxoffstart, holderland, oldserver, oldserverreview, oldpreview, holderrefused, again: againMode, oldscan, orient, nogpu, softgpu, motorpositions, faultypixels, panel, dustpv, full, replay, reopen, jobQueue, fail, viewer, live, landing, library, libviewer, mixedfolder, unreadablerecord, secondpreview, addscan, scanscreen, stopthenadd, stopthenscan, scanincountdown, stopsaving, stopended, stoppreview, leftunread, nextscan, strandedsave, takeoverleft, leftforanother, newerunread, takeoverlibraries, olderrecent, reloadmidscan, tasksunread, takenwhileopening, takeoversaving, readonlyscan, addbuttons, addtoold, addrefused, folderfull, watchfolder, refusedstart, unanswered, twolibraries, leftpreview, noframes, passingfailure, recordsgone, unreadableheader, abandonedrun, tworuns, swappedpreview, latechunk, lateframes, mapok, mapsearch, mapnear, probeoff, edge, speed, sliders, edits: framesMode, edits2: frames2Mode, races, folder, livestop, qsswitch, stuckfolder, blocksitself, short, recover, broken, cutnext, goneunseen, gonebackoff };
async function run(out) {
  if (!["landing", "library", "libviewer", "mixedfolder", "unreadablerecord", "newerunread", "addbuttons", "scanscreen", "addtoold", "folderfull", "noframes", "passingfailure", "recordsgone", "unreadableheader", "softgpu", "holderland", "landingasksnoresolution", "frameresolution", "wideframe", "dmaxoff", "dmaxoffstart", "oldserver", "oldserverreview", "oldpreview", "holderrefused"].includes(R().mode))
    await scan(out);
  await MODES[R().mode](out);
}

async function runOneAndAnswer(cmd) {
  const out = {};
  let err = null;
  try {
    ({ browserContextId: R().ctx } = await cdp("Target.createBrowserContext"));
    R().sid = await newTabWithOwnSession();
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
  const runsUnderWay = new Set();
  for await (const line of createInterface({ input: process.stdin })) {
    if (!line.trim()) continue;
    const cmd = JSON.parse(line);
    const p = run0.run({ ...cmd }, () => runOneAndAnswer(cmd));
    runsUnderWay.add(p);
    p.finally(() => runsUnderWay.delete(p));
  }
  await Promise.all(runsUnderWay);
} catch (e) {
  console.error(String(e && e.stack || e));
  process.exitCode = 1;
} finally {
  try { ws && ws.close(); } catch (e) {}
  proc.kill();
  await lookAgainIn(200);
  rmSync(prof, { recursive: true, force: true });
}
