// SPDX-License-Identifier: GPL-2.0-or-later
import { spawn } from "node:child_process";
import { mkdtempSync, readFileSync, readdirSync, existsSync, rmSync, writeFileSync, appendFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { createInterface } from "node:readline";
import { AsyncLocalStorage } from "node:async_hooks";

const [chrome] = process.argv.slice(2);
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
const sleep = ms => new Promise(r => setTimeout(r, ms));
let ws, seq = 0;
const pending = new Map(), networkRequests = [];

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
  for (let t = 0; t < ms; t += 100) {
    const v = await ev(expr, s).catch(e => { thrown = e.message; return false; });
    if (v) return v;
    await sleep(100);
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
const SCAN_JSON = '(async()=>{try{const d=await (await (await (await navigator.storage.getDirectory())' +
  '.getDirectoryHandle("lib")).getDirectoryHandle("scans")).getDirectoryHandle(cur);' +
  'return JSON.parse(await (await (await d.getFileHandle("scan.json")).getFile()).text())}catch(e){return null}})()';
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
const LIB_LS = (name = "lib") => `(async()=>{const r={};
  const walk=async(d,at)=>{for await(const [n,h] of d.entries()){
    if(h.kind==="directory"){await walk(h,at+n+"/");continue}
    const f=await h.getFile();r[at+n]={size:f.size,text:/\\.(txt|json)$/.test(n)?await f.text():""}}};
  let d;try{d=await (await navigator.storage.getDirectory()).getDirectoryHandle(${JSON.stringify(name)})}catch(e){return r}
  await walk(d,"");return Object.fromEntries(Object.entries(r).sort((a,b)=>a[0]<b[0]?-1:1))})()`;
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
const MODES_WITHOUT_PROBE = ["wideframe", "probeoff", "slowfolder", "short", "recover", "cutnext", "goneunseen", "gonebackoff"];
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
  await ev('(()=>{const s=document.getElementById("skipdev");if(toggleOn(s)!==' + (R().mode === "slowfolder") + ')s.click()})()');
}
const previewEnd = () => until('!pvOpen() && scanHasPageJob && frames.length === 6 && drawnFrameMarks.length === 6', "preview end", 90000);

async function full(out) {
  await ev("keepSpoolsForTests=1");
  await ev(COUNTDOWN_NEVER_ENDS);
  out.scanFile = await ev(SCAN_JSON);
  for (const k of ["w", "w", "d"]) await key(k);
  await until('[...document.querySelectorAll("#keys b")].map(b=>b.textContent).join() === "+2,-1,0,0"', "clicks");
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
  await until('[...document.querySelectorAll("#keys b")].map(b=>b.textContent).join() === "0,0,0,+1"', "dvorak D+");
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
  out.dng1 = await fileB64("scans/" + out.strip + "/raw/01.dng");
  out.jpg1 = await fileB64("scans/" + out.strip + "/out/01.jpg");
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
  await until('frames.length === 6 && pvImg && drawnFrameMarks.length === 6', "reopened", 30000);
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
__ops.stripRefused=(__ops.stripRefused||0)+1;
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
  out.refusedWhileStreaming = await ev("[__ops.stripRefused||0,!!pvOpen()]");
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
const keysNow = '[...document.querySelectorAll("#keys b")].map(b=>b.textContent).join()';
const bigSum = '(()=>{const c=document.getElementById("big"),d=c.getContext("2d").getImageData(0,0,c.width,c.height).data;let s=0;for(let i=0;i<d.length;i+=4)s+=d[i]+d[i+1]+d[i+2];return [c.width,c.height,s]})()';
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
  await ev(OPS0);
  await ev('Promise.all([ft("stripPrint",800),ft("stripPrint",800),ft("previewPrint",3,200)])');
  out.jump = await ev("__seq.filter(x=>x[0]==='<')");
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
  out.halfJpeg = await fileB64("scans/" + out.strip + "/out/06.jpg");
  await ev(COUNTDOWN_NEVER_ENDS);
  await until('document.getElementById("un").disabled === false', "undo live");
  await scanNow();
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  out.reload = { frames: await ev("frames.map(f=>f.n)"), undo: await ev(stacks),
                 off: await ev('document.getElementById("un").disabled') };
}
const LOADED_WITH_A_FRAME_PICKED = 'frames.length && !pvOpen() && scanHasPageJob && sel';
const holdScan = (ms) => 'window.__fail=async n=>{if(/scan\\.json$/.test(n))await new Promise(y=>setTimeout(y,' + ms + '))}';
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
  const at = "scans/" + out.strip + "/";
  out.liveJpeg = await fileB64(at + "out/01.jpg");
  out.liveThumb = await fileB64(at + "out/thumbs/01.jpg");
  out.liveDng = await fileB64(at + "raw/01.dng");
  out.preview = await fileB64(at + "raw/preview.dng");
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
  const base = "scans/" + out.strip + "/";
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
async function slowfolder(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "await new Promise(y=>setTimeout(y,300))");
  await ev(SPOOLS);
  await previewEnd();
  await onlyFrame1();
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].every(j=>j.closed)', "frame 1 written", 240000);
  await ev(WR_IDLE);
  out.spool1 = await ev("__spool.splice(0)");
  await ev("SD.spoolCapBytesOrNull=64<<10");
  await pick(6);
  await key("Enter");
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
                jpg1: await fileB64("scans/" + out.strip + "/out/01.jpg"),
                jpg3: await fileB64("scans/" + out.strip + "/out/03.jpg") };
}

const inPage = (fn, ...args) => ev("(" + fn.toString() + ")(..." + JSON.stringify(args) + ")");
const NN2 = (n) => String(n).padStart(2, "0");
const V9_FRAME = (n, o = {}) => Object.assign({
  n, decision: "confirmed", ppi: null, focus_probe: null, fastest: false, hdr: false, name: "",
  cmyd: [0, 0, 0, 0],
  rotate: 0, dust: false, detail: { nr_sensor: 0, nr_chroma: 0 }, focus: null,
  raw: null, failed: null, out: null, earlier: [] }, o);
const V9_RAW = (n, bytes) => ({ file: "raw/" + NN2(n) + ".dng", bytes, sha256: "ab".repeat(32),
                                task: 7, boot: 1, columns: null, rows: null });
const V9_OUT = (n) => ({ file: "out/" + NN2(n) + ".jpg", thumb: "out/thumbs/" + NN2(n) + ".jpg",
                         libft: "1.0.0-alpha1", emulsion: "portra400", paper: "", cmyd: [0, 0, 0, 0],
                         rotate: 0, dust: false,
                         detail: { nr_sensor: 1, nr_chroma: 2 } });
const V9_SCAN = (frames, o = {}) => Object.assign({
  schema: 9, created: "2026-11-26T10:00:00",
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
  const s1 = V9_SCAN([
    V9_FRAME(1, { raw: V9_RAW(1, 10), out: V9_OUT(1) }),
    V9_FRAME(2, { raw: V9_RAW(2, 10) }),
    V9_FRAME(3, { raw: V9_RAW(3, 10) }),
    V9_FRAME(4, { raw: V9_RAW(4, 10), out: V9_OUT(4) }),
    V9_FRAME(5, { raw: V9_RAW(5, 10), out: V9_OUT(5) }),
    V9_FRAME(6, { raw: V9_RAW(6, 10), out: V9_OUT(6) }),
    V9_FRAME(7, { decision: "pending" }),
  ], { proxy: "raw/strip.dng" });
  const one = V9_SCAN([V9_FRAME(1, { raw: V9_RAW(1, 4) })]);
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
    await P("t/scans/2026-11-26_006/scan.json", J({ schema: 10, anything: [1] }));
    await P("t/scans/2026-11-26_008/scan.json", J(Object.assign({}, one, { schema: 0 })));
    window.__calls = {};
  }, s1, one, lib1);
  out.before = await inPage(() => __kit.texts("t"));
  out.open = await inPage(async () => libOpen(await __kit.dirAt("t")));
  out.scans = await inPage(async () => libScans(await __kit.dirAt("t")));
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
      const { emulsion, paper, ...rest } = o;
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
    const id = await scanName("2026-11-26");
    r.id = id;
    r.made = await said(scanWrite(id, one, true));
    r.dirs = await __kit.dirs("t/scans/" + id);
    r.read = await scanRead(id);
    r.taken = await said(scanWrite(id, one, true));
    const ps = ["a", "b", "c", "d", "e"].map((look) =>
      said(scanWrite(id, Object.assign({}, one, { paper: look }))));
    r.chain = await Promise.all(ps);
    r.last = (await scanRead(id)).scan.paper;
    const f = "scans/" + id + "/scan.json";
    r.calls = window.__calls[f];
    r.peak = window.__peak[f];
    await __kit.put("t/" + f, "{oops");
    r.overBroken = await said(scanWrite(id, one));
    r.brokenText = (await __kit.texts("t/scans/" + id))["scan.json"];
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
  await ev(`document.querySelector('#ed-keys button[aria-label="C plus"]').click()`);
  await until(`${FRAME_2_OF_001}.then(f=>f.cmyd[0]===4)`, "C+ kept", 30000);
  await ev('document.getElementById("ed-cmp").click()');
  await until('!document.getElementById("ed-fb").hidden&&document.getElementById("ed-b").width>0', "base beside current", 30000);
  out.compare = await ev(`({pressed:document.getElementById("ed-cmp").getAttribute("aria-pressed"),
    captions:[...document.querySelectorAll("#ed-bed figcaption")].map(c=>c.textContent),
    differ:(()=>{const p=(id)=>{const c=document.getElementById(id);return [...c.getContext("2d").getImageData(0,0,c.width,c.height).data]};
      const a=p("ed-a"),b=p("ed-b");return a.length===b.length&&a.some((v,i)=>v!==b[i])})()})`);
  await ev('document.getElementById("ed-reset").click()');
  await until(`${FRAME_2_OF_001}.then(f=>f.cmyd.every(c=>c===0))`, "reset kept", 30000);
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
  await until("started(frame(1))&&" + OFF("ffast") + "&&" + EST_IS_A_TIME, "frame 1 started");
  out.locked = await ev(PANEL_STATE);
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
  await new Promise((y) => setTimeout(y, 500));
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
  out.scanFile = await ev(SCAN_JSON);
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
  await until('frames.length === 6 && pvImg && drawnFrameMarks.length === 6', "reopened", 30000);
  out.holderGiven = await ev("holderOf()");
  out.nf = await ev("frames.length");
  out.planned = await ev("frames.filter(f=>f.ppi>0).length");
  out.said = await ev('document.getElementById("rst").textContent');
  out.err = await ev('document.getElementById("rst").classList.contains("err")');
}
const MODES = { wideframe, landingasksnoresolution, frameresolution, dmaxoff, dmaxoffstart, holderland, oldserver, oldserverreview, oldpreview, holderrefused, again: againMode, oldscan, orient, nogpu, softgpu, motorpositions, panel, dustpv, full, replay, reopen, jobQueue, fail, viewer, live, landing, library, libviewer, mapok, mapsearch, mapnear, probeoff, edge, speed, edits: framesMode, edits2: frames2Mode, races, folder, livestop, qsswitch, slowfolder, short, recover, broken, cutnext, goneunseen, gonebackoff };
async function run(out) {
  if (!["landing", "library", "libviewer", "softgpu", "holderland", "landingasksnoresolution", "frameresolution", "wideframe", "dmaxoff", "dmaxoffstart", "oldserver", "oldserverreview", "oldpreview", "holderrefused"].includes(R().mode))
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
  await sleep(200);
  rmSync(prof, { recursive: true, force: true });
}
