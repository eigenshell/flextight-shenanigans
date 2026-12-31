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
      windowsVirtualKeyCode: { ArrowLeft: 37, ArrowUp: 38, ArrowRight: 39, ArrowDown: 40 }[name] }, R().sid);
};
const sliderAt = (box, name, share) => ev(`(()=>{const i=document.querySelector('#${box} input[aria-label="${name}"]');
  i.scrollIntoView({block:"nearest"});const r=i.getBoundingClientRect();return [r.left+r.width*${share},r.top+r.height/2]})()`);
async function pressStep(box, label) {
  const [x, y] = await ev(`(()=>{const b=document.querySelector('#${box} button[aria-label="${label}"]');
    b.scrollIntoView({block:"nearest"});const r=b.getBoundingClientRect();return [r.left+r.width/2,r.top+r.height/2]})()`);
  await mouse("mousePressed", x, y);
  await mouse("mouseReleased", x, y);
}
async function dragSlider(box, name, fromShare, ...toShares) {
  const [x0, y] = await sliderAt(box, name, fromShare);
  let from = x0;
  await mouse("mousePressed", x0, y);
  for (const toShare of toShares) {
    const [to] = await sliderAt(box, name, toShare);
    for (let i = 1; i <= 8; i++) await mouse("mouseMoved", from + (to - from) * i / 8, y);
    from = to;
  }
  await mouse("mouseReleased", from, y);
}
const HOLD_A_SLIDER = `window.__slider=(box,name)=>{
  const i=document.querySelector("#"+box+' input[aria-label="'+name+'"]'),send=(type)=>i.dispatchEvent(new PointerEvent(type,{bubbles:true}));
  return{down:()=>send("pointerdown"),cancel:()=>send("pointercancel"),up(){send("pointerup");i.dispatchEvent(new Event("change",{bubbles:true}))},
    to(...values){for(const v of values){i.value=v;i.dispatchEvent(new Event("input",{bubbles:true}))}}}};0`;
async function doubleClickSlider(box, name, share = 0.5) {
  const [x, y] = await sliderAt(box, name, share);
  for (const count of [1, 2]) {
    await mouse("mousePressed", x, y, count);
    await mouse("mouseReleased", x, y, count);
  }
}
const COLOUR_SLIDERS = ["Cyan", "Magenta", "Yellow", "Density"], TONE_SLIDERS = ["Blacks", "Shadows", "Highlights", "Whites"];
const SLIDER_BUTTONS = [...COLOUR_SLIDERS, ...TONE_SLIDERS].flatMap((name) => [name + " up", name + " down"]);
const clickSliderButton = (box, name) => ev(`document.querySelector('#${box} button[aria-label="${name}"]').click()`);
const slideOneStep = (box, name) => ev(`(()=>{const i=document.querySelector('#${box} input[aria-label="${name}"]');
  i.value=+i.value+1;i.dispatchEvent(new Event("input",{bubbles:true}))})()`);
const slidersIn = (box) => ev(`Object.fromEntries([...document.querySelectorAll("#${box} .sl")]
  .filter((r)=>r.offsetParent).map((r)=>[r.querySelector("i").textContent,
    [r.querySelector("b").textContent,+r.querySelector("input").value]]))`);
const BIG_LEFT_QUARTER_OF_FRAME_INSIDE_THE_HANDLES = '(async()=>{do await new Promise(requestAnimationFrame);while(render.busy||!bigPrint);' +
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
const IS_THE_SCAN_LOG_WRITTEN_AT_ANY_TIME = "/(^|\\/)scan(_\\d+)?\\.log(\\.crswap)?$/.test";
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
  window.__calls={};window.__closed={};window.__open={};window.__peak={};window.__begun={};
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
    window.__begun[n]=window.__begun[n]||Date.now();
    window.__open[n]=(window.__open[n]||0)+1;
    window.__peak[n]=Math.max(window.__peak[n]||0,window.__open[n]);
    w.write=async b=>{await window.__fail(n);if(${IS_THE_SCAN_LOG_WRITTEN_AT_ANY_TIME}(n))return wr(b);
      window.__writes++;window.__calls[n]=(window.__calls[n]||0)+1;return wr(b)};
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
    if(${IS_THE_SCAN_LOG_WRITTEN_AT_ANY_TIME}(n))continue;
    const f=await h.getFile();r[at+n]={size:f.size,text:/\\.(txt|json)$/.test(n)?await f.text():""}}};
  let d;try{d=await (await navigator.storage.getDirectory()).getDirectoryHandle(${JSON.stringify(name)})}catch(e){return r}
  for(let left=${LISTINGS_STARTED_OVER_WHEN_A_FILE_IS_BEING_SAVED};;left--)
    try{r={};await walk(d,"");break}
    catch(e){if(!left||!/^(NotFound|NotReadable)Error$/.test(e.name))throw e;await new Promise(y=>setTimeout(y,50))}
  return Object.fromEntries(Object.entries(r).sort((a,b)=>a[0]<b[0]?-1:1))})()`;
const LIB_NAMES = LIB_LS() + ".then(r=>Object.keys(r))";
const WR_IDLE = "Promise.all([...writerFinishedByKey.values()]).then(async()=>{" +
  "while(focusCropsWaiting.length||focusCropUnderWay)await new Promise(y=>setTimeout(y,20))})";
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
const MODES_WITHOUT_PROBE = ["retryframes", "rescanframe", "reloadmidrescan", "previewretry", "retrygreyed", "wideframe", "probeoff", "stuckfolder", "blocksitself", "short", "recover", "cutnext", "goneunseen", "gonebackoff", "stopthenadd", "stopthenscan", "scanincountdown", "stopsaving", "stopended", "nextscan", "strandedsave", "takeoverleft", "takeoverlibraries", "reloadmidscan", "reloadstepheld", "tasksunread", "takeoversaving", "idlecontrol"];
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
async function landWithALibrary() {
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
}
async function landAndPick(out) {
  await landWithALibrary();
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
  await ev("endCountdown()");
  await pick(1);
  await key("Backspace");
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
  await until(AGAIN_OFFERED, "Retry preview offered", 30000);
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
  await scanLogTab([], b);
  await inTab(b, async () => {
    setTimeout(() => { throw new Error("while watching"); });
    st("said while watching");
    await new Promise((resolve) => setTimeout(resolve, 200));
    await scanLogFlushAll();
  });
  await ev("scanLogFlushAll()");
  out.logWhileWatching = await inTab(b, (f) => __log.lines(f), out.folder);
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
  await ev("scanLogFlushAll()", b);
  out.logAfterTakingOver = await inTab(b, (f) => __log.lines(f), out.folder);
  out.logOfTheOneTakenOver = await linesOfTheScanLog(out.folder);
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
  await pressStep("keys", "Magenta up");
  await pressStep("keys", "Magenta up");
  await pressStep("keys", "Blacks down");
  await until(scanHas('F(1).cmyd.join(" ")==="0 2 0 0"&&F(1).tone.join(" ")==="-1 0 0 0"'), "the steps saved");
  out.stepped = await slidersIn("keys");
  await dragSlider("keys", "Yellow", 0.5, 0.7);
  out.yellowDragged = await slidersIn("keys");
  await pressRealKey("ArrowUp");
  await pressRealKey("ArrowUp");
  out.yellowUp = await slidersIn("keys");
  await pressRealKey("ArrowDown");
  out.yellowDown = await slidersIn("keys");
  out.frameAfterUpAndDown = await ev("sel");
  await ev('document.getElementById("fno").dispatchEvent(new PointerEvent("pointerdown",{bubbles:true}))');
  await pressRealKey("ArrowUp");
  out.afterAPressElsewhere = await slidersIn("keys");
  await dragSlider("keys", "Yellow", 0.5, 0.7);
  await pressStep("keys", "Magenta up");
  await pressRealKey("ArrowUp");
  out.upAfterAButton = await slidersIn("keys");
  await pressRealKey("ArrowRight");
  await until("sel===2", "the next frame");
  await pressRealKey("ArrowUp");
  out.upOnTheNextFrame = await slidersIn("keys");
  await pick(1);
  await dragSlider("keys", "Shadows", 0.5, 1);
  await pressStep("keys", "Shadows up");
  out.toneEnd = await slidersIn("keys");
  await ev("reset()");
  await until(IDLE, "steps reset");
  await ev("(()=>{for(let i=0;i<34;i++)click(0,1)})()");
  await until(IDLE, "clicks past the end");
  out.beyond = await slidersIn("keys");
  await pressStep("keys", "Cyan up");
  out.steppedBeyond = await slidersIn("keys");
  await ev(`document.querySelector('#keys input[aria-label="Cyan"]').focus()`);
  await pressRealKey("ArrowRight");
  await pressRealKey("ArrowLeft");
  await pressRealKey("ArrowLeft");
  for (const type of ["keyDown", "keyUp"])
    await cdp("Input.dispatchKeyEvent", { type, key: "ArrowDown", code: "ArrowDown", windowsVirtualKeyCode: 40, modifiers: 2 }, R().sid);
  out.focusedBeyond = await slidersIn("keys");
  await ev("document.activeElement.blur()");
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
const START_THE_SCAN_LOG = (isNewScan) => "scanLogStart(cur," + isNewScan + ")";
const WHITE_CLIPPED = "White clipped, colours may be off. Scan this frame again with Fast.";
const NO_CROP_WAITS = "!focusCropsWaiting.length&&!focusCropUnderWay";
const focusFilesOf = async (folder) =>
  Object.fromEntries(Object.entries(await ev(SHA_OF_FOLDER_FILES(folder))).filter(([name]) => name.startsWith("focus/")));
const NOTE_WHEN_A_WHOLE_WINDOW_DNG_BEGINS = `(()=>{window.__wholeDngsBegun=[];const p=W.postMessage.bind(W);
W.postMessage=(m,t)=>{if(m.op==="dngBegin"&&m.a[0]===0)__wholeDngsBegun.push(Date.now());p(m,t||[])}})()`;
async function mapok(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(NOTE_WHEN_A_WHOLE_WINDOW_DNG_BEGINS);
  await mapCheck(out);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  out.wholeDngsBegun = await ev("__wholeDngsBegun");
  out.begun = await ev("Object.entries(__begun).filter(([name])=>/\\/focus\\//.test(name))");
  out.log = await linesOfTheScanLog(out.folder);
  out.focusFiles = await focusFilesOf(out.folder);
  out.focusDngs = {};
  for (const name of Object.keys(out.focusFiles)) out.focusDngs[name] = await fileB64("scans/" + out.folder + "/" + name);
  await reload();
  await until('typeof frames === "object" && frames.length >= 1 && !pvOpen() && fm.ok', "reloaded", 60000);
  out.again = await ev('(async()=>{await ft("focusmapUse",focusMapHolderType);await planFor([1]);' +
    'return (await ft("tasks",cur)).map(t=>[t.source,t.n,t.reference>0,t.frame])})()');
  await ev(START_THE_SCAN_LOG(false));
  await until("stripWhoseReviewHandlesItsQueue===cur", "the queue followed", 30000);
  await ev("countdownMs=300;rescan.add(1);maybeStart()");
  await until(SHARE_TASK_AS_BOOLEAN_NOT_ITS_DATA + "&&!rescan.size&&[...stripTasksById.values()].every(j=>j.closed)", "frame 1 scanned again", 120000);
  await until(NO_CROP_WAITS, "the second scan's crops written", 30000);
  out.logAgain = await linesOfTheScanLog(out.folder);
  out.focusFilesAgain = await focusFilesOf(out.folder);
}
async function cropsunsaved(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev('window.__fail=async n=>{if(/\\/focus\\//.test(n))throw new DOMException("no access","NotAllowedError")}');
  await mapCheck(out);
  await until(NO_CROP_WAITS, "no crop waiting", 30000);
  out.status = { said: await rst(), isError: await ev('document.getElementById("rst").classList.contains("err")') };
  out.log = await linesOfTheScanLog(out.folder);
  out.focusFiles = await focusFilesOf(out.folder);
  out.tooMany = await inPage(async (folder) => {
    const MB = 1024 * 1024, cal = new Uint8Array(40 * MB);
    for (const part of [1, 2, 3, 4, 5]) {
      const line = scanLog(cur, "focus.crop", { frames: [1], offset: part }),
        scored = focusCropScored(cur, { id: 9999, name: "crowd", frames: [1] }, part, part);
      focusCropKeep(scored, { raw: new Uint8Array(20 * MB), cal: () => cal, kv: { px: "64" }, head: "" }, line);
    }
    const waiting = focusCropsWaiting.length + 1;
    while (focusCropsWaiting.length || focusCropUnderWay) await new Promise((y) => setTimeout(y, 20));
    await scanLogFlush(cur);
    return { waiting, lines: (await __log.lines(folder)).filter((l) => /^focus.crop/.test(l.topic)), left: focusCropsScored() };
  }, out.folder);
  await ev('window.__fail=async n=>{if(/\\/raw\\/preview1/.test(n))throw new DOMException("disk full","QuotaExceededError")}');
  await ev("previewWrite(cur,false)");
  out.logOfAPreviewNotSaved = await linesOfTheScanLog(out.folder);
}
const planted = (folder) => inPage(async (folder) => {
  await __kit.put("lib/scans/" + folder + "/focus/01_001_-5.dng", 4);
  await __kit.put("lib/scans/" + folder + "/focus/01_002_5.dng", 5);
}, folder);
const FRAME_1_SCANNED = 'framesWithDngInLibrary.includes(1)&&[...stripTasksById.values()].every(j=>j.closed)';
async function probereload(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await ev(KIT);
  await planted(out.folder);
  await ev(HOLD_THE_PROBE_AFTER_TWO_CROPS);
  await onlyFrame1();
  await until("window.__heldAfterTwo", "the second sweep waits", 120000);
  out.scoredBefore = await ev("focusCropsScored().map(c=>c.offset)");
  await ev('focusCropScored(cur,{id:9999,name:"gone",frames:[2]},1,7)');
  out.logBefore = await linesOfTheScanLog(out.folder);
  out.focusFilesBefore = await focusFilesOf(out.folder);
  await reload();
  await until('typeof frames==="object"&&frames.length>=1&&!pvOpen()&&fm.ok', "reloaded", 60000);
  await ev(START_THE_SCAN_LOG(false));
  await until(FRAME_1_SCANNED, "frame 1 scanned", 120000);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  out.leftScored = await ev("focusCropsScored()");
  out.scanEnd = await scanNow();
  out.log = await linesOfTheScanLog(out.folder);
  out.focusFiles = await focusFilesOf(out.folder);
}
const HOLD_THE_PROBE_AFTER_TWO_CROPS = "{const real=probeStepOnTheCropsArrived;" +
  "probeStepOnTheCropsArrived=j=>j.sharp.length===2?new Promise(()=>{window.__heldAfterTwo=1}):real(j)}";
async function scoredTwoCropsOfFrame1() {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await ev(HOLD_THE_PROBE_AFTER_TWO_CROPS);
  await onlyFrame1();
  await until("window.__heldAfterTwo", "two crops scored", 120000);
}
const REVIEW_FOLLOWS_ITS_QUEUE = 'typeof stripWhoseReviewHandlesItsQueue==="string"&&!!cur&&stripWhoseReviewHandlesItsQueue===cur';
async function cropsOverAfterTheReload(out) {
  await ev(START_THE_SCAN_LOG(false));
  await until("!focusCropsScored().length", "every crop settled", 60000);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  await quiet();
  out.log = await linesOfTheScanLog(out.folder);
  out.focusFiles = await focusFilesOf(out.folder);
}
async function probestoppedunseen(out) {
  await scoredTwoCropsOfFrame1();
  await ev("focusCropScored(cur," + share1 + ",9,99)");
  await linesOfTheScanLog(out.folder);
  await ev("eventStream.close();0");
  await ev('api("/api/tasks/"+' + share1 + '.id,{method:"DELETE"}).then(()=>0)');
  await reload();
  await until(REVIEW_FOLLOWS_ITS_QUEUE, "reloaded", 60000);
  out.task = await ev(share1 + "&&[" + share1 + ".srv," + share1 + ".closed]");
  await cropsOverAfterTheReload(out);
}
async function windowendedunseen(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await ev('noFocusAnswerIsDue=()=>new Promise(()=>{});window.__fail=n=>/\\/raw\\/1_01/.test(n)?new Promise(()=>{}):0');
  await onlyFrame1();
  releaseGatedStream();
  await until('lastQ.tasks.length>1&&lastQ.tasks.every(t=>ended(t.state))&&SD.wholes(cur).then(w=>w.some(x=>x[0].startsWith("w01")))',
              "frame 1 in the browser, not saved", 120000);
  await linesOfTheScanLog(out.folder);
  out.scored = await ev("focusCropsScored().length");
  await reload();
  await until(REVIEW_FOLLOWS_ITS_QUEUE, "reloaded", 60000);
  out.task = await ev(share1 + "&&[" + share1 + ".srv," + share1 + ".closed]");
  await until("framesWithDngInLibrary.includes(1)", "frame 1 saved after the reload", 60000);
  await cropsOverAfterTheReload(out);
}
const NO_EVENTS_UNTIL_LET_THROUGH = `(()=>{const Real=window.EventSource;let late=[];
  window.__letEvents=()=>{const run=late;late=null;for(const f of run)f()};
  window.EventSource=function(url){if(!late)return new Real(url);const heard=[];let real=null;
    const me={readyState:0,close(){me.readyState=2;if(real)real.close()},addEventListener(...a){heard.push(a);if(real)real.addEventListener(...a)}};
    late.push(()=>{if(me.readyState===2)return;real=new Real(url);for(const a of heard)real.addEventListener(...a);real.onopen=()=>me.onopen&&me.onopen()});
    return me};
  window.EventSource.CLOSED=2})()`;
async function probelistunread(out) {
  await scoredTwoCropsOfFrame1();
  if (R().mode === "probelistunreadnopreview") await ev('SD.remove(cur,"strip")');
  await linesOfTheScanLog(out.folder);
  await quiet();
  const added = [];
  for (const source of [REFUSE_THE_TASK_LIST, NO_EVENTS_UNTIL_LET_THROUGH])
    added.push((await cdp("Page.addScriptToEvaluateOnNewDocument", { source }, R().sid)).identifier);
  await reload();
  for (const identifier of added) await cdp("Page.removeScriptToEvaluateOnNewDocument", { identifier }, R().sid);
  await until("window.__listsRefused>0&&" + REVIEW_FOLLOWS_ITS_QUEUE, "open without a task list", 60000);
  await ev(START_THE_SCAN_LOG(false));
  await sleep(1500);
  out.logUnread = await linesOfTheScanLog(out.folder);
  out.scoredUnread = await ev("focusCropsScored().length");
  await ev("__isListRefused=0;__letEvents()");
  await cropsOverAfterTheReload(out);
}
const LEFTOVER = { name: "w02_h12345678", task: 77, boot: 77, windowLines: 15000 };
const plantALeftoverWindow = (leftover) => inPage(async ({ name, task, boot, windowLines }) => {
  const p = [...stripTasksById.values()].find((j) => j.kind === "scan").td.parts[1],
    text = (t) => new TextEncoder().encode(t),
    head = p.head.replace(/^\s*(bits|encoding|lines)\s*=.*\n/gm, ""),
    parts = [];
  let index = 0;
  const record = (type, body) => {
    const h = new DataView(new ArrayBuffer(REC_HEADER_BYTES));
    h.setUint8(0, type);
    h.setUint32(1, index++, true);
    h.setUint32(5, body.length, true);
    parts.push(h.buffer, body);
  };
  record(REC.HEAD, text(head + "lines=" + p.lineCount + "\n"));
  record(REC.CAL, p.cal());
  if (p.faul) record(REC.FAUL, p.faul);
  for (let at = 0; at < p.raw.length; at += p.lineBytes) record(REC.IMAGE, p.raw.slice(at, at + p.lineBytes));
  record(REC.END, text("crop=1"));
  record(REC.HEAD, text(head.replace(/^\s*crop\s*=.*$/m, "crop=0") + "lines=" + 2 * windowLines + "\n"));
  const line = new Uint8Array(p.lineBytes).fill(7);
  for (let n = 0; n < windowLines; n++) record(REC.IMAGE, line);
  const strips = await (await navigator.storage.getDirectory()).getDirectoryHandle("strips"),
    dir = await strips.getDirectoryHandle(encodeURIComponent(cur)),
    w = await (await dir.getFileHandle(name + "@" + boot + "." + task + ".rec", { create: true })).createWritable();
  await w.write(new Blob([...parts, new Uint8Array(5)]));
  await w.close();
  ss("focusCropsScored", JSON.stringify([...focusCropsScored(),
    { scanId: cur, boot, task, name, frames: [2], part: 1, offset: 33 }]));
}, leftover);
const leftoverNow = () => inPage(async (name) => {
  const found = (await SD.list(cur)).find(([n]) => n === name);
  if (!found) return null;
  const bytes = await (await found[3].getFile()).arrayBuffer();
  return [bytes.byteLength, [...new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))].join()];
}, LEFTOVER.name);
const NOTE_EACH_FOCUS_ANSWER = `(()=>{const f0=window.fetch;window.fetch=async(u,o)=>{const r=await f0(u,o);
  if(o&&o.method==="PUT"&&/\\/focus$/.test(String(u)))logSay("test","focus answered");return r}})()`;
async function leftoverwindow(out) {
  await scoredTwoCropsOfFrame1();
  await plantALeftoverWindow(LEFTOVER);
  out.before = await leftoverNow();
  await linesOfTheScanLog(out.folder);
  const { identifier } = await cdp("Page.addScriptToEvaluateOnNewDocument", { source: NOTE_EACH_FOCUS_ANSWER }, R().sid);
  await reload();
  await cdp("Page.removeScriptToEvaluateOnNewDocument", { identifier }, R().sid);
  await until('typeof logLines==="object"&&logLines.some(l=>/focus answered/.test(l))', "the waiting probe answered", 60000);
  await cropsOverAfterTheReload(out);
  const NAMED = "l=>l.includes(" + JSON.stringify(LEFTOVER.name + "]") + ")&&/ (end|fail)/.test(l)";
  await until("logLines.some(" + NAMED + ")", "the leftover file read", 30000);
  out.order = await ev("[logLines.findIndex(l=>/focus answered/.test(l)),logLines.findIndex(" + NAMED + ")]");
  out.readSaid = await ev("logLines.find(" + NAMED + ")");
  out.after = await leftoverNow();
  out.tooMuch = await inPage(async ({ name, task, boot }) => {
    const read = await SD.readStoredCrops({ strip: cur, name, id: task, boot }, 1000);
    return [read.why, Object.values(read.parts).filter((part) => part.whole && part.raw).length];
  }, LEFTOVER).catch((e) => e.message);
  out.discarded = {};
  for (const when of ["waiting", "reading", "finishing"])
    out.discarded[when] = await inPage(async ({ name, task, boot }, folder, when) => {
      const crop = { scanId: cur, boot, task, name, frames: [2], part: 1, offset: 33 },
        read = SD.readStoredCrops, wait = noFocusAnswerIsDue, keep = focusCropKeep, notKept = focusCropNotKept,
        place = libPlace, waiting = focusCropsWaiting,
        calls = [];
      let goOn;
      const held = new Promise((y) => (goOn = y));
      ss("focusCropsScored", JSON.stringify([crop]));
      focusCropKeep = (scored) => {
        calls.push("kept");
        focusCropsWaiting.push({ ...scored, dir: lib.dir, folder: Promise.resolve(folder), isGone: false });
      };
      focusCropNotKept = () => calls.push("not kept");
      noFocusAnswerIsDue = () => (when === "waiting" ? held : Promise.resolve());
      SD.readStoredCrops = async (...of) => {
        calls.push("read");
        if (when !== "waiting") await held;
        return read(...of);
      };
      try {
        const over = focusCropsFromTheBrowserKeep([crop]);
        if (when === "finishing")
          libPlace = async (...of) => {
            goOn();
            await over;
            return place(...of);
          };
        await focusCropsDiscard(folder);
        goOn();
        await over;
        calls.push(focusCropsWaiting.length + " waiting");
      } finally {
        libPlace = place;
        focusCropsWaiting = waiting;
        SD.readStoredCrops = read;
        noFocusAnswerIsDue = wait;
        focusCropKeep = keep;
        focusCropNotKept = notKept;
      }
      return calls;
    }, LEFTOVER, out.folder, when).catch((e) => e.message);
  out.beforeAnError = await inPage(async ({ name, task, boot }) => {
    const [, , , handle] = (await SD.list(cur)).find(([n]) => n === name),
      records = [];
    let isWindow = false,
      index = 0;
    const record = (type, body) => {
        const h = new DataView(new ArrayBuffer(REC_HEADER_BYTES));
        h.setUint8(0, type);
        h.setUint32(1, index++, true);
        h.setUint32(5, body.length, true);
        records.push(h.buffer, body);
      },
      parse = recParser((type, i, body) => {
        isWindow = isWindow || (type === REC.HEAD && /^\s*crop\s*=\s*0/m.test(new TextDecoder().decode(body)));
        if (!isWindow) record(type, body.slice());
      }),
      file = await handle.getFile();
    parse(new Uint8Array(await file.slice(0, 8 << 20).arrayBuffer()));
    if (!isWindow) return "no window in the first bytes";
    record(REC.ERROR, new TextEncoder().encode("the lamp went out"));
    const dir = await (await (await navigator.storage.getDirectory()).getDirectoryHandle("strips")).getDirectoryHandle(encodeURIComponent(cur)),
      w = await (await dir.getFileHandle("w03_h12345678@" + boot + "." + task + ".rec", { create: true })).createWritable();
    await w.write(new Blob(records));
    await w.close();
    const said = [];
    for (const parts of [[1], [1, 2]]) {
      const read = await SD.readStoredCrops({ strip: cur, name: "w03_h12345678", id: task, boot, parts }, 128 << 20);
      said.push([read.ok, read.why, logLines.findLast((l) => l.includes("w03_h12345678]")).replace(/^.*\]:? /, "")]);
    }
    return said;
  }, LEFTOVER).catch((e) => e.message);
}
const DELETED = "2026-12-24_001",
  STRIPS_DELETED = [DELETED + ".preview1", DELETED + ".preview2", DELETED],
  STRIPS_OF_OTHERS = ["2026-12-24_0010.preview1", "2026-12-24_0010", DELETED + ".preview7", DELETED + ".preview2x"];
const stripsPlanted = () => inPage(async (ids) => {
  const there = [];
  for (const id of ids) if ((await SD.list(id)).some(([name]) => name.startsWith("w01"))) there.push(id);
  return there;
}, [...STRIPS_DELETED, ...STRIPS_OF_OTHERS]);
const VIEWER_SAID = 'document.getElementById("vw-say").textContent';
async function deleteInTheViewer(folder, button) {
  await clickDeleteOf(folder);
  await until('document.getElementById("vw-dlg").open', "the question");
  await ev('document.getElementById("' + button + '").click()');
}
async function numberusedagain(out) {
  await previewEnd();
  await ev(KIT);
  await ev("window.__savingEnds=new Promise(y=>window.__endSaving=y);window.__fail=async n=>{if(/\\/raw\\/1_01/.test(n))await __savingEnds}");
  await ev(COUNTDOWN_NEVER_ENDS);
  await onlyFrame1();
  releaseGatedStream();
  await until('lastQ.tasks.length>1&&lastQ.tasks.every(t=>ended(t.state))&&SD.wholes(cur).then(w=>w.some(x=>x[0].startsWith("w01")))',
              "frame 1 in the browser, not saved", 120000);
  await inPage(async (folder) => {
    const files = [];
    for (const [name, id, boot, handle] of await SD.list(cur))
      files.push([name + "@" + boot + "." + id + ".rec", new Uint8Array(await (await handle.getFile()).arrayBuffer())]);
    window.__left = { files, record: await libText(await (await libFolder(folder)).getFileHandle("preview1.json")) };
    window.__plant = async (strip, isWanted) => {
      for (const [name, bytes] of __left.files) if (isWanted(name)) await __kit.put("strips/" + encodeURIComponent(strip) + "/" + name, bytes);
    };
    __endSaving();
  }, out.folder);
  await until("framesWithDngInLibrary.includes(1)", "frame 1 saved", 60000);
  await quiet();
  await inPage(async (deleted, strips) => {
    for (const folder of [deleted, deleted + ".preview7"]) await __kit.put("lib/scans/" + folder + "/preview1.json", __left.record);
    await __kit.put("lib/scans/" + deleted + "/raw/1_09.dng", 4);
    await __kit.put("lib/scans/" + deleted + ".preview7/raw/1_09.dng", 4);
    for (const strip of strips) await __plant(strip, () => true);
  }, DELETED, [...STRIPS_DELETED, ...STRIPS_OF_OTHERS]);
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(3), "the library", 30000);
  await deleteInTheViewer(DELETED, "vw-dn");
  await sleep(300);
  out.refusedByTheUser = await stripsPlanted();
  await ev('window.__removeFolder=libRemoveFolder;libRemoveFolder=async()=>{throw new Error("the disk says no")}');
  await deleteInTheViewer(DELETED, "vw-dy");
  await until("/the disk says no/.test(" + VIEWER_SAID + ")", "the delete failed");
  out.deleteFailed = await stripsPlanted();
  await ev("libRemoveFolder=__removeFolder");
  await deleteInTheViewer(DELETED, "vw-dy");
  await until(VW_DRAWN(2) + "&&/deleted " + DELETED + "$/.test(" + VIEWER_SAID + ")", "deleted", 30000);
  out.deleted = await stripsPlanted();
  out.newFolder = await ev('libNewFolder("2026-12-24").then(place=>place.folder)');
  await inPage(async (folder) => {
    await __kit.put("lib/scans/" + folder + "/preview1.json", __left.record);
    await __plant(folder + ".preview1", (name) => name.startsWith("strip@"));
    const sweep = spoolSweep;
    spoolSweep = async (...of) => (window.__have = [...(await sweep(...of))]);
  }, DELETED);
  await ev("location.hash=" + JSON.stringify("s=" + DELETED));
  await until("!!window.__have", "the new scan's files swept", 60000);
  await sleep(3000);
  out.have = await ev("__have");
  out.saved = (await ev(LIB_NAMES)).filter((name) => name.startsWith("scans/" + DELETED + "/raw/"));
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(3), "the library again", 30000);
  await ev("{const D=FileSystemDirectoryHandle.prototype,remove=D.removeEntry;D.removeEntry=async function(...of){" +
    'if(this.name==="strips")throw new DOMException("no removal","NotAllowedError");return remove.apply(this,of)}}');
  await deleteInTheViewer(DELETED + ".preview7", "vw-dy");
  await until(VW_DRAWN(2) + "&&/deleted " + DELETED + ".preview7$/.test(" + VIEWER_SAID + ")", "deleted all the same", 30000);
  out.removalSaid = await ev('logLines.filter(l=>/no removal/.test(l))');
}
const QUESTION = 'document.getElementById("vw-dlg").open&&document.getElementById("vw-dq").textContent';
async function deleteasks(out) {
  await openScanLogLibrary([]);
  const saved = V10_SCAN([V10_FRAME(1, { raw: Object.assign(V10_RAW(1, 4), { file: "raw/1_01.dng" }) })]);
  await inPage(async (unscanned, saved) => {
    const put = __kit.put, w1 = "w01_h00000001", w2 = "w02_h00000002";
    for (const folder of ["none", "new", "unread", "unlisted"]) await put("lib/scans/" + folder + "/preview1.json", unscanned);
    for (const folder of ["saved", "again"]) {
      await put("lib/scans/" + folder + "/preview1.json", saved);
      await put("lib/scans/" + folder + "/raw/1_01.dng", 4);
    }
    await put("lib/scans/grows/preview1.json", unscanned);
    await put("lib/scans/told/preview1.json", unscanned);
    await put("lib/scans/told/scan.log", new Blob([SCAN_LOG_FILE_START]));
    for (const name of ["01_001_9", "01_002_-7"]) await put("lib/scans/told/focus/" + name + ".dng", 4);
    for (const file of ["grows.preview1/" + w1 + "@1.7", "none.preview1/strip@1.6", "new.preview1/" + w2 + "@1.8", "new.preview1/" + w1 + "@1.7",
                        "saved.preview1/" + w1 + "@1.7", "again.preview1/" + w1 + "@2.7", "unread.preview1/" + w1 + "@1.7"])
      await put("strips/" + file + ".rec", 4);
    window.__everything = async () => {
      window.__isReadable = true;
      const files = [await __kit.texts("lib/scans"), await __kit.texts("strips")];
      window.__isReadable = false;
      return JSON.stringify(files);
    };
    const D = FileSystemDirectoryHandle.prototype, open = D.getDirectoryHandle;
    D.getDirectoryHandle = function (name, options) {
      if (!window.__isReadable && this.name === "strips" && name === "unread.preview1") return Promise.reject(new DOMException("no read", "NotReadableError"));
      return open.call(this, name, options);
    };
  }, JSON.stringify(V10_SCAN([V10_FRAME(1), V10_FRAME(2)])), JSON.stringify(saved));
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(8), "the library", 30000);
  out.asked = {};
  out.unchangedByNo = {};
  for (const folder of ["none", "new", "saved", "again", "told", "unread", "unlisted"]) {
    if (folder === "unlisted") await ev('window.__strips=SD.strips;SD.strips=async()=>{throw new DOMException("no list","NotReadableError")}');
    const before = await ev("__everything()");
    await clickDeleteOf(folder);
    await until(QUESTION + "||/deleted " + folder + "$/.test(" + VIEWER_SAID + ")", folder + " asked or deleted", 20000);
    out.asked[folder] = await ev(QUESTION);
    if (!out.asked[folder]) continue;
    await ev('document.getElementById("vw-dn").click()');
    await sleep(300);
    out.unchangedByNo[folder] = before === (await ev("__everything()"));
  }
  if (!out.asked.new) return;
  await ev("SD.strips=__strips;window.__isReadable=true");
  await deleteInTheViewer("new", "vw-dy");
  await until("/deleted new$/.test(" + VIEWER_SAID + ")", "deleted after yes", 20000);
  out.left = await ev('__kit.texts("strips").then(files=>Object.keys(files).filter(name=>name.startsWith("new")))');
  const STRIPS_THAT_GREW = 'SD.strips().then(strips=>strips.filter(strip=>strip.startsWith("grows")).sort())';
  await clickDeleteOf("grows");
  await until(QUESTION, "the first question");
  out.grows = [await ev(QUESTION)];
  await ev('__kit.put("strips/grows.preview1/w02_h00000002@1.8.rec",4)');
  await ev('document.getElementById("vw-dy").click()');
  await until(QUESTION + "||/deleted grows$/.test(" + VIEWER_SAID + ")", "asked again or deleted", 20000);
  out.grows.push(await ev(QUESTION));
  if (!out.grows[1]) return;
  out.stillThere = (await ev(LIB_NAMES)).includes("scans/grows/preview1.json");
  await ev('__kit.put("strips/grows.preview2/w01_h00000001@1.9.rec",4)');
  await ev('document.getElementById("vw-dy").click()');
  await until("/deleted grows$/.test(" + VIEWER_SAID + ")", "deleted", 20000);
  out.grew = await ev(STRIPS_THAT_GREW);
  await toldIsNotDeleted(out);
}
async function toldIsNotDeleted(out) {
  const refusedToDelete = async () => {
    await until("/^delete told: /.test(" + VIEWER_SAID + ")", "refused", 20000);
    return ev(VIEWER_SAID);
  };
  await ev('untilDone(new Promise(y=>window.__developed=y),DEVELOPING,"told.preview1");0');
  await clickDeleteOf("told");
  await until(QUESTION + "||/^delete told: /.test(" + VIEWER_SAID + ")", "refused or asked", 20000);
  out.whileDeveloping = await ev(VIEWER_SAID);
  if (await ev(QUESTION)) return;
  await ev('__developed();document.getElementById("vw-say").textContent=""');
  await clickDeleteOf("told");
  await until(QUESTION, "the question about two crops");
  await ev('__kit.put("lib/scans/told/focus/01_009_5.dng",4)');
  await ev('document.getElementById("vw-dy").click()');
  await until(QUESTION + "||/deleted told$/.test(" + VIEWER_SAID + ")", "asked again or deleted", 20000);
  out.askedAboutMoreCrops = await ev(QUESTION);
  if (!out.askedAboutMoreCrops) return;
  await ev('document.getElementById("vw-dn").click()');
  await ev('__kit.rm("lib/scans/told/focus/01_009_5.dng")');
  await inPage(async () => {
    const D = FileSystemDirectoryHandle.prototype, { removeEntry, getDirectoryHandle } = D,
      px = 64, whites = new Uint16Array(200 * px * 3).fill(300, 0, 100 * px * 3).fill(50000, 100 * px * 3),
      cal = new Uint8Array(whites.buffer), raw = new Uint8Array(new Uint16Array(74 * px * 3).fill(9000).buffer),
      part = { raw, cal: () => cal, faul: null, kv: { px: String(px) }, head: "crop=1\npx=64\nx=0\nbin=1\nppi=6300\nlines=99\n" },
      isTold = (dir) => dir.name === "told", id = "told.preview1";
    let goOn;
    const held = new Promise((y) => (goOn = y));
    D.getDirectoryHandle = async function (name, options) {
      if (name === "focus" && isTold(this)) await held;
      return getDirectoryHandle.call(this, name, options);
    };
    D.removeEntry = async function () {
      throw new DOMException("no writing", "NoModificationAllowedError");
    };
    window.__letGo = () => {
      D.removeEntry = removeEntry;
      goOn();
    };
    await scanLogStart(id, false);
    for (const offset of [11, 12])
      focusCropKeep(focusCropScored(id, { id: 9100 + offset, name: "w", frames: [1] }, 1, offset), part, scanLog(id, "focus.crop", { frames: [1], offset }));
  });
  await deleteInTheViewer("told", "vw-dy");
  out.removalFailed = await refusedToDelete();
  await ev("__letGo()");
  await until(NO_CROP_WAITS, "the crops written", 30000);
  out.toldAfterwards = await inPage(async () => {
    await scanLogFlush("told.preview1");
    return { names: Object.keys(await __kit.everyText("lib/scans/told")).sort(), scored: focusCropsScored(),
             lines: (await ft("logRead", await scanLogBytes(await (await (await __kit.dirAt("lib/scans/told")).getFileHandle("scan.log")).getFile()))).trim().split("\n")
               .map((l) => JSON.parse(l)).filter((l) => /^(focus|start|scan\.not)/.test(l.topic)).map((l) => [l.topic, l.offset ?? l.file ?? l.why]) };
  });
  out.saidWhileTheLogWasUnread = await inPage(async () => {
    const id = "told.preview1", held = {},
      linesOf = async () => {
        await scanLogFlush(id);
        const file = await (await (await __kit.dirAt("lib/scans/told")).getFileHandle("scan.log")).getFile();
        return (await ft("logRead", await scanLogBytes(file))).trim().split("\n").map((l) => JSON.parse(l));
      };
    for (const [name, say] of Object.entries({
      "frames.undecided": () => framesUndecidedSay(id, null, [1], "a rule of the test"),
      "scan.not_deleted": () => scanNotDeletedSay(id, new Error("a reason of the test"), lib.dir)})) {
      const before = (await linesOf()).length;
      await scanLogDiscardAnd(async () => {
        throw new Error("not removed");
      }, "told").catch(() => {});
      let letGo;
      await new Promise((locked) => navigator.locks.request("scan-log:told", () => new Promise((y) => {
        letGo = y;
        locked();
      })));
      const saidAt = Date.now();
      say();
      await new Promise((y) => setTimeout(y, 1500));
      letGo();
      await new Promise((y) => setTimeout(y, 1000));
      const lines = (await linesOf()).slice(before);
      held[name] = { topics: lines.map((l) => l.topic), lateMs: lines.filter((l) => l.topic === name).map((l) => new Date(l.t).getTime() - saidAt) };
    }
    return held;
  });
  await ev('libRemoveFolder=async()=>{throw new DOMException("it is gone","NotFoundError")};document.getElementById("vw-say").textContent=""');
  await deleteInTheViewer("told", "vw-dy");
  await refusedToDelete();
  await sleep(500);
  await ev('scanLogFlush("told.preview1")');
  out.notDeletedLinesOnceGone = await inPage(async () =>
    (await ft("logRead", await scanLogBytes(await (await (await __kit.dirAt("lib/scans/told")).getFileHandle("scan.log")).getFile())))
      .split("\n").filter((l) => l.includes('"scan.not_deleted"')).length);
  await toldByALaterPage(out);
}
async function toldByALaterPage(out) {
  const LINES_OF_TOLD = `(async()=>{await scanLogFlush("told.preview1");
    const file=await(await(await __kit.dirAt("lib/scans/told")).getFileHandle("scan.log")).getFile();
    return(await ft("logRead",await scanLogBytes(file))).trim().split("\\n").map((l)=>JSON.parse(l))})()`;
  out.byALaterPage = {};
  for (const [topic, act] of [
    ["frames.undecided", () => ev('undecideOnDiskOrOnceOpened("told.preview1")')],
    ["scan.not_deleted", async () => {
      await ev('libRemoveFolder=async()=>{throw new DOMException("no writing","NoModificationAllowedError")}');
      await deleteInTheViewer("told", "vw-dy");
      await until("/^delete told: /.test(" + VIEWER_SAID + ")", "refused", 20000);
    }]]) {
    await reload();
    await until("typeof scanLog==='function'&&lib.state==='library'", "the library after a reload", 30000);
    await ev(KIT);
    await until('!!document.querySelector("#lib .vw-scan[data-id=told]")', "the viewer after a reload", 30000);
    const before = await ev(LINES_OF_TOLD);
    await act();
    await sleep(1000);
    out.byALaterPage[topic] = { before, added: (await ev(LINES_OF_TOLD)).slice(before.length) };
  }
  const before = await ev(LINES_OF_TOLD);
  await ev('scanLogDrop(scanLogPlaces.get("told.preview1").log);framesUndecidedSay("told.preview1",null,[1],"a rule of the test")');
  await sleep(1000);
  out.afterTheLogWasGivenUp = (await ev(LINES_OF_TOLD)).slice(before.length);
}
async function deletewhilestarting(out) {
  await previewEnd();
  await ev(KIT);
  await ev(COUNTDOWN_NEVER_ENDS);
  await inPage((folder) => __kit.put("lib/scans/" + folder + "/raw/1_09.dng", 4), out.folder);
  await pick(1);
  await key("Enter");
  await until(decIs(1, "confirmed"), "frame 1 confirmed");
  await until("!!cancelCountdown", "the countdown");
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(1), "the library", 30000);
  await deleteInTheViewer(out.folder, "vw-dn");
  await sleep(500);
  out.countdownAfterNo = await ev("!!cancelCountdown");
  await clickDeleteOf(out.folder);
  await until(QUESTION, "the question");
  out.countdownWhileAsking = await ev("!!cancelCountdown");
  const isScanStarted = R().mode === "deletewhilestarted";
  if (isScanStarted) {
    await ev("endCountdown();enqueue(todoFrames()).then(()=>0)");
    await until('lastQ.tasks.some(t=>t.kind==="scan"&&!ended(t.state))', "the window started");
  }
  await ev('document.getElementById("vw-dy").click()');
  await until("/deleted " + out.folder + "$|^delete /.test(" + VIEWER_SAID + ")", "answered", 30000);
  await sleep(500);
  out.said = await ev(VIEWER_SAID);
  out.countdownAfterYes = await ev("!!cancelCountdown");
  out.mayStillQueue = await ev("mayQueueFrames()");
  out.files = (await ev(LIB_NAMES)).filter((name) => name.startsWith("scans/"));
  out.scans = await ev('api("/api/tasks").then(q=>q.tasks.filter(t=>t.kind==="scan"&&!ended(t.state)).length)');
  if (isScanStarted) releaseGatedStream();
}
async function deletewhilesaving(out) {
  await previewEnd();
  await ev(KIT);
  await ev("window.__savingEnds=new Promise(y=>window.__endSaving=y);window.__fail=async n=>{if(/\\/raw\\/1_01/.test(n))await __savingEnds}");
  await ev(COUNTDOWN_NEVER_ENDS);
  await onlyFrame1();
  releaseGatedStream();
  await until('lastQ.tasks.length>1&&lastQ.tasks.every(t=>ended(t.state))&&SD.wholes(cur).then(w=>w.some(x=>x[0].startsWith("w01")))',
              "frame 1 in the browser, not saved", 120000);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  const isRemovalFailing = R().mode === "deletewhilesavingfails";
  if (isRemovalFailing) await ev(START_THE_SCAN_LOG(true) + ';libRemoveFolder=async()=>{throw new DOMException("the disk says no","NoModificationAllowedError")}');
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(1), "the library", 30000);
  await clickDeleteOf(out.folder);
  await until(QUESTION, "the question");
  out.asked = await ev(QUESTION);
  await sleep(300);
  out.writersWhileAsking = await ev("[...writersByWindowTask.values()].filter(q=>!q.dead).length");
  const isYes = R().mode !== "deletewhilesavingno";
  await ev('document.getElementById("' + (isYes ? "vw-dy" : "vw-dn") + '").click()');
  await sleep(500);
  await ev("__endSaving()");
  if (isYes) await until("/deleted " + out.folder + "$|^delete /.test(" + VIEWER_SAID + ")", "deleted", 30000);
  await until("!writersByWindowTask.size", "no writer", 60000);
  await sleep(1500);
  out.said = await ev(VIEWER_SAID);
  out.files = (await ev(LIB_NAMES)).filter((name) => name.startsWith("scans/"));
  out.folders = await ev('__kit.dirs("lib/scans")');
  out.windowsLeft = await ev('SD.strips().then(async strips=>(await Promise.all(strips.map(s=>SD.list(s)))).flat().map(([name])=>name))');
  if (isRemovalFailing) out.log = await linesOfTheScanLog(out.folder);
  if (isYes) return;
  out.saved = await inPage(async (folder) => {
    const dir = await libFolder(folder),
      { raw } = JSON.parse(await libText(await dir.getFileHandle("preview1.json"))).frames.find((f) => f.n === 1),
      bytes = await (await (await libFileAt(dir, "raw/1_01.dng")).getFile()).arrayBuffer(),
      hash = [...new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))].map((b) => b.toString(16).padStart(2, "0")).join("");
    return { recorded: raw && [raw.bytes, raw.sha256], onDisk: [bytes.byteLength, hash] };
  }, out.folder);
}
async function sweptwhileswitching(out) {
  await previewEnd();
  await ev(KIT);
  await ev("cur").then((id) => (out.scanId = id));
  await inPage(async (record) => {
    await __kit.put("lib/scans/B/preview1.json", record);
    await __kit.put("lib/scans/B/raw/1_01.dng", 4);
  }, JSON.stringify(V10_SCAN([V10_FRAME(1, { raw: Object.assign(V10_RAW(1, 4), { file: "raw/1_01.dng" }) })])));
  await ev('window.__savingEnds=new Promise(y=>window.__endSaving=y);window.__fail=async n=>{if(/\\/raw\\/1_01/.test(n))await __savingEnds}');
  await ev(COUNTDOWN_NEVER_ENDS);
  await onlyFrame1();
  releaseGatedStream();
  const FILE_THERE = "SD.wholes(" + JSON.stringify(out.scanId) + ').then(w=>w.some(x=>x[0].startsWith("w01")))';
  await until("lastQ.tasks.length>1&&lastQ.tasks.every(t=>ended(t.state))&&" + FILE_THERE, "frame 1 in the browser, not saved", 120000);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  await quiet();
  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await ev("window.__removed=[];{const list=SD.list,remove=SD.remove;let calls=0;" +
    "SD.remove=(s,n)=>{__removed.push([s,n]);remove(s,n)};" +
    (R().mode === "switchedwhiledeciding"
      ? "const ask=ft.t;ft.t=async(...of)=>{const r=await ask(...of);if(of[2]==='spoolSweep'&&!calls++){window.__sweeping=1;await new Promise(y=>window.__goOn=y)}return r}}"
      : "SD.list=async s=>{const r=await list(s);if(s===" + JSON.stringify(out.scanId) + "&&++calls===2){window.__sweeping=1;await new Promise(y=>window.__goOn=y)}return r}}"));
  await ev("location.hash=" + JSON.stringify("s=" + out.folder));
  await until("window.__sweeping", "the first scan's files listed", 60000);
  await ev("window.__fail=()=>0;__endSaving()");
  await ev('location.hash="s=B"');
  await until('/^B/.test(openScanId)&&framesWithDngInLibrary.includes(1)&&stripWhoseReviewHandlesItsQueue===cur', "the second scan open", 60000);
  await ev("__goOn()");
  await sleep(1000);
  out.removed = await ev("__removed.filter(([s])=>s===" + JSON.stringify(out.scanId) + ")");
  out.isThere = await ev(FILE_THERE);
  if (!out.isThere) return;
  await ev("location.hash=" + JSON.stringify("s=" + out.folder));
  await until("openScanId===" + JSON.stringify(out.scanId) + "&&framesWithDngInLibrary.includes(1)", "frame 1 saved at last", 60000);
  out.isSaved = (await ev(LIB_NAMES)).includes("scans/" + out.folder + "/raw/1_01.dng");
}
const fileerror = async (out) => {
  await ev("{const real=answer;let calls=0;answer=j=>{if(j.kind==='scan'&&j.td&&!calls++){j.td.parts={};j.td.msg({ev:'err',m:'the disk went away'})}return real(j)}}");
  await probefails(out);
};
async function stepfails(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await ev(KIT);
  await inPage((record) => __kit.put("lib/scans/B/preview1.json", record), JSON.stringify(V10_SCAN([V10_FRAME(1)])));
  out.scanId = await ev("cur");
  await ev('window.__asked=0;probeStepOnTheCropsArrived=async()=>{__asked++;throw new Error("no step to take")}');
  await onlyFrame1();
  await until("__asked>0", "the step failed", 120000);
  await until(share1 + '.srv==="waiting"', "the probe waits", 60000);
  for (let event = 0; event < 4; event++) await ev("onQueue(lastQ)");
  out.asked = await ev("__asked");
  out.isStillWaiting = await ev(share1 + '.srv==="waiting"&&!' + share1 + ".nopeak&&!" + share1 + ".closed");
  await ev("probeStepOnTheCropsArrived=()=>new Promise((_,no)=>{window.__failTheStep=()=>no(new Error('failed after the switch'))});onQueue(lastQ).then(()=>0)");
  await inPage(() => {
    const held = [],
      goOnAfterTheSwitch = () => new Promise((goOn) => held.push(goOn)),
      j = [...stripTasksById.values()].find((task) => task.kind === "scan"),
      scanId = cur,
      heldStep = probeStepOnTheCropsArrived,
      measured = { ...j, answering: 0, sharp: [] };
    probeStepOnTheCropsArrived = (task) => (task === measured ? Promise.resolve({ measure: [[1, 5]] }) : heldStep(task));
    const realOp = ft.t;
    ft.t = async (op, ...rest) => {
      if (op === "probeCheck") return new Promise(() => {});
      if (op === "focusmapFound") {
        await goOnAfterTheSwitch();
        throw new Error("the peak could not be added");
      }
      if (op !== "probeReplay") return realOp(op, ...rest);
      await goOnAfterTheSwitch();
      throw new Error("the crops could not be read");
    };
    const measuring = answer(measured);
    let hear;
    edgeFollow(j, { onEachInTurnWithReplay: (run) => (hear = run) }, goOnAfterTheSwitch().then(() => ({ edge: {} })));
    const checking = hear({ ev: "lines", p: { cal: () => null } });
    afterFollow({ ...j, found: {} }, { onEachInTurnWithReplay: (run) => (hear = run) }, Promise.resolve({ probe_band: [0] }));
    hear({ ev: "lines", p: { kv: {} }, b: new Uint8Array(2), n: 1 }).then(() => hear({ ev: "end" }));
    const realApi = api;
    api = async (path, options) => {
      if (path !== "/api/focusmap" || !options) return realApi(path, options);
      await goOnAfterTheSwitch();
      throw new Error("the scanner kept its own");
    };
    const mapping = putLineTheEnginesMapAlreadyHas(scanId, "a line", []);
    window.__endTheRestAfterTheSwitch = async () => {
      while (held.length < 4) await new Promise((later) => setTimeout(later, 20));
      for (const goOn of held) goOn();
      await Promise.all([measuring, checking, mapping]);
      await edgeSay(j, { blocks: [{ verdict: "out" }] }, scanId);
      await calibCheck(scanId, j.body.window, true, null);
    };
  });
  await until("!!window.__failTheStep", "a step under way");
  await ev('location.hash="s=B"');
  await until("cur!==" + JSON.stringify(out.scanId) + "&&/^B/.test(cur)", "another scan open", 30000);
  await ev("__failTheStep()");
  await ev("__endTheRestAfterTheSwitch()");
  await sleep(300);
  out.misfiled = await ev('[...scanLogsNotStarted.values()].flatMap(l=>l.waiting).filter(e=>/^focus/.test(e.topic)).map(e=>e.topic)');
  await ev(SCAN_LOG_KIT);
  await ev("scanLogFlushAll()");
  out.log = await inPage((f) => __log.lines(f), out.folder);
  out.logOfTheOther = await inPage(() => __log.lines("B"));
}
async function probefails(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  if (R().mode === "failsafterthechoice")
    await ev('calibCheck=async()=>{throw new Error("no calibration to read")}');
  await onlyFrame1();
  await until(SHARE_TASK_AS_BOOLEAN_NOT_ITS_DATA + "&&" + share1 + ".nopeak&&[...stripTasksById.values()].every(j=>j.closed)", "the probe failed", 120000);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  await quiet();
  out.log = await linesOfTheScanLog(out.folder);
  out.focusFiles = await focusFilesOf(out.folder);
}
const COUNT_THE_LINES_ON = (topic) => `{
  const real = scanLog;
  window.__linesOnIt = 0;
  scanLog = (id, topic, ...rest) => {
    const line = real(id, topic, ...rest);
    if (topic === ${JSON.stringify(topic)}) __linesOnIt++;
    return line;
  };
}`;
async function crophalfheld(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await ev(COUNT_THE_LINES_ON("focus.crop"));
  await onlyFrame1();
  await until("__linesOnIt===1", "the first crop scored", 120000);
  await sleep(3100);
  releaseGatedStream();
  await until("__linesOnIt>1", "the second crop scored", 120000);
  await until(share1 + ".closed", "the window over", 120000);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  await quiet();
  out.log = await linesOfTheScanLog(out.folder);
}
async function cropleft(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await ev(KIT);
  await inPage((record) => __kit.put("lib/scans/B/preview1.json", record), JSON.stringify(V10_SCAN([V10_FRAME(1)])));
  const scanId = await ev("cur");
  await ev(COUNT_THE_LINES_ON("focus.crop_received"));
  await onlyFrame1();
  await until("__linesOnIt===1", "the first crop received", 120000);
  out.leftAt = await ev("Date.now()");
  await ev('location.hash="s=B"');
  await until("/^B/.test(cur)", "another scan open", 30000);
  await ev("location.hash=" + JSON.stringify("s=" + scanId));
  await until("cur===" + JSON.stringify(scanId), "the scan open again", 30000);
  await until(SHARE_TASK_AS_BOOLEAN_NOT_ITS_DATA + "&&" + share1 + ".td", "its stream followed again", 30000);
  out.returnedAt = await ev("Date.now()");
  releaseGatedStream();
  await until(share1 + ".closed", "the window over", 120000);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  await quiet();
  out.log = await linesOfTheScanLog(out.folder);
}
const failsatthestream = async (out) => {
  await ev("{const real=answer;let calls=0;answer=j=>{if(j.kind==='scan'&&j.td&&!calls++)SD.drop(j.td,'the stream was cut');return real(j)}}");
  await probefails(out);
};
async function cropheld(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await onlyFrame1();
  await until(SHARE_TASK_AS_BOOLEAN_NOT_ITS_DATA + "&&" + share1 + ".closed", "the window over", 120000);
  await until(NO_CROP_WAITS, "the crops written", 30000);
  await quiet();
  out.state = await ev(share1 + ".srv");
  out.log = await linesOfTheScanLog(out.folder);
}
async function deletedscan(out) {
  await openScanLogLibrary([]);
  const record = V10_SCAN([V10_FRAME(1, { raw: Object.assign(V10_RAW(1, 4), { file: "raw/1_01.dng" }) })]);
  await inPage(async (record) => {
    for (const folder of ["A", "B"]) {
      await __kit.put("lib/scans/" + folder + "/preview1.json", JSON.stringify(record, null, 2));
      await __kit.put("lib/scans/" + folder + "/raw/1_01.dng", 4);
      await scanLogStart(folder + ".preview1", true);
    }
    for (const name of ["05-06_002_9", "05_007_9", "06_008_9"]) await __kit.put("lib/scans/B/focus/" + name + ".dng", 4);
  }, record);
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(2), "the library", 30000);
  await clickDeleteOf("A");
  await until('document.getElementById("vw-dlg").open', "the question");
  await inPage(() => {
    window.__events = [];
    window.__let = {};
    const F = FileSystemFileHandle.prototype, D = FileSystemDirectoryHandle.prototype,
      { createWritable } = F, { removeEntry } = D,
      kindOf = (name) => (/^A\/focus\//.test(name) ? "crop" : name === "A/scan.log" ? "log" : null);
    window.__kindsHeld = { crop: new Promise((y) => (__let.crop = y)), log: new Promise((y) => (__let.log = y)) };
    F.createWritable = async function (options) {
      const path = (await (await __kit.dirAt("lib/scans")).resolve(this) || []).join("/"), kind = kindOf(path),
        writable = await createWritable.call(this, options), close = writable.close.bind(writable);
      if (!kind) return writable;
      __events.push(kind + " begun");
      writable.close = async () => {
        await __kindsHeld[kind];
        try {
          await close();
        } finally {
          __events.push(kind + " over");
        }
      };
      return writable;
    };
    D.removeEntry = async function (name, options) {
      __events.push("removal");
      return removeEntry.call(this, name, options);
    };
    const px = 64, lines = 74, whites = new Uint16Array(200 * px * 3).fill(300, 0, 100 * px * 3).fill(50000, 100 * px * 3),
      cal = new Uint8Array(whites.buffer), raw = new Uint8Array(new Uint16Array(lines * px * 3).fill(9000).buffer),
      part = { raw, cal: () => cal, faul: null, kv: { px: String(px) }, head: "crop=1\npx=64\nx=0\nbin=1\nppi=6300\nlines=99\n" };
    [["A", [1]], ["A", [1]], ["B", [5, 6]], ["B", [5, 6]]].forEach(([folder, frames], at) => {
      const scanId = folder + ".preview1", line = scanLog(scanId, "focus.crop", { frames, offset: -7 });
      focusCropKeep(focusCropScored(scanId, { id: 9000 + at, name: "w", frames }, 1, -7), part, line);
    });
    scanLogFlush("A.preview1");
  });
  await until('["crop begun","log begun"].every(e=>__events.includes(e))', "both writes under way", 20000);
  await ev('scanLog("A.preview1","focus.crop",{frames:[1],offset:8});document.getElementById("vw-dy").click()');
  await until("/ focus crop/.test(" + QUESTION + ")", "asked again about the crop that came", 20000);
  await ev('document.getElementById("vw-dy").click()');
  await sleep(500);
  await ev('__events.push("crop let go");__let.crop()');
  await sleep(500);
  await ev('__events.push("log let go");__let.log()');
  await until(VW_DRAWN(1), "deleted", 30000);
  await until(NO_CROP_WAITS, "no crop waiting", 30000);
  out.files = await inPage(async () => {
    await scanLogFlushAll();
    return Object.keys(await __kit.everyText("lib/scans")).sort();
  });
  out.events = await ev("__events");
  out.scored = await ev("focusCropsScored()");
  out.logOfB = await inPage(() => __log.lines("B"));
  out.pairSaid = await fileB64("scans/B/focus/05-06_003_-7.dng");
  out.folders = (await ev("__kit.dirs(\"lib/scans\")")).filter((name) => name.split("/").length === 2);
}
const mapsearch = (out) => mapCheck(out);
const mapnear = (out) => mapCheck(out, 50);
async function probeoff(out) {
  await ev(START_THE_SCAN_LOG(true));
  await ev(COUNTDOWN_NEVER_ENDS);
  await previewEnd();
  await onlyFrame1();
  await until(SHARE_TASK_AS_BOOLEAN_NOT_ITS_DATA, "window posted", 30000);
  out.body = await ev(share1 + ".body");
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].filter(j=>j.kind==="scan").every(j=>j.closed)',
              "window ended", 120000);
  out.map = await ev('get("/api/focusmap")');
  out.scanEnd = await scanNow();
  out.log = await linesOfTheScanLog(out.folder);
}
async function edge(out) {
  await ev(START_THE_SCAN_LOG(true));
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
  await until(NO_CROP_WAITS, "the crops written", 30000);
  out.log = await linesOfTheScanLog(out.folder);
  out.focusFiles = await focusFilesOf(out.folder);
}

const LOOK = `(()=>{const q=s=>document.querySelector(s),bg=e=>e&&getComputedStyle(e).backgroundColor,
  hs=[...document.querySelectorAll("button:not(.sl button)")].filter(b=>b.offsetParent).map(b=>b.getBoundingClientRect().height);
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
  await until(NO_CROP_WAITS, "the crops written", 30000);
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
  out.log = await linesOfTheScanLog(out.folder);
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
  out.log = await linesOfTheScanLog(out.folder);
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
  await ev("scanLogFlushAll()");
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
  await ev('stripFocusPut("film_shift_mm = 0.500\\n"+openScan.focus)');
  await scanNow();
  await ev('SD.remove(cur,"strip")');
  await until(opfsLs(out.strip) + '.then(r=>!r.some(f=>f.name.startsWith("strip@")))', "preview spool removed", 10000);
  await ev("scanLogFlushAll()");
  await reload();
  await until('typeof streamedPreview === "object" && !!streamedPreview.keep', "preview for the screen", 30000);
  await until('framesWithDngInLibrary.includes(3) && [...stripTasksById.values()].some(j=>j.kind==="scan") && [...stripTasksById.values()].every(j=>j.closed)', "frame 3 written", 180000);
  await ev(WR_IDLE);
  await scanNow();
  out.again = { focus: await ev("openScan.focus"), files: await ev(LIB_NAMES), calls: await ev("Object.keys(window.__calls).sort()"),
                landed: await ev("framesWithDngInLibrary.slice()"),
                job: await ev("openScan.job"), tasks: await ev(tasksNow),
                previews: await ev('api("/api/tasks").then(q=>q.tasks.filter(x=>x.kind==="preview").map(x=>[x.id,x.state]))'),
                nf: await ev("frames.length"), strip: await ev(STRIP_PRINT),
                st45: await ev(afterQueueTableSync("[4,5].map(n=>stateOf(frames.find(f=>f.n===n)))")),
                q45: await ev("[4,5].map(n=>!!jobOf(n))"),
                jpg1: await fileB64("scans/" + out.folder + "/out/1_01.jpg"),
                jpg3: await fileB64("scans/" + out.folder + "/out/1_03.jpg") };
  out.log = await linesOfTheScanLog(out.folder);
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
  schema: 11, created: "2026-11-26T10:00:00",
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
  const everyText=async(p,at="",r={})=>{for await(const [n,h] of (await dirAt(p)).entries())
    if(h.kind==="directory")await everyText(p+"/"+n,at+n+"/",r);else r[at+n]=await (await h.getFile()).text();return r};
  const texts=async p=>Object.fromEntries(Object.entries(await everyText(p)).filter(([n])=>!${IS_THE_SCAN_LOG_WRITTEN_AT_ANY_TIME}(n)));
  const dirs=async(p,at="",r=[])=>{for await(const [n,h] of (await dirAt(p)).entries())
    if(h.kind==="directory"){r.push(at+n+"/");await dirs(p+"/"+n,at+n+"/",r)}return r.sort()};
  window.__kit={root,dirAt,put,rm,texts,everyText,dirs}})()`;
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
    await P("t/scans/2026-11-26_006/scan.json", J({ schema: 12, anything: [1] }));
    await P("t/scans/2026-11-26_008/scan.json", J(Object.assign({}, one, { schema: 0 })));
    window.__calls = {};
  }, s1, one, lib1);
  out.before = await inPage(() => __kit.texts("t"));
  out.open = await inPage(async () => libOpen(await __kit.dirAt("t")));
  out.scans = await inPage(async () => {
    const { folders, unknown } = await libFoldersLastNameFirst(await __kit.dirAt("t")), scans = [];
    for (const { name, handle } of folders) scans.push(...(await folderLook(name, handle)).previews);
    return { unknown, scans };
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
const RECORD_FILE_READS = `(()=>{if(window.__reads)return;window.__reads=[];window.__listed=[];
  const D=FileSystemDirectoryHandle.prototype,en=D.entries;D.entries=async function*(){
    __listed.push((await (await navigator.storage.getDirectory()).resolve(this)||[]).join("/"));yield* en.call(this)};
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
  note:(s.querySelector("p.note:not(.vw-unknown)")||{}).textContent||"",unknown:(s.querySelector(".vw-unknown")||{}).textContent||"",text:s.textContent,
  frames:[...s.querySelectorAll("figure")].map(f=>{const i=f.querySelector("img");
    return {n:+f.dataset.n,state:f.dataset.state,img:i?i.naturalWidth+"x"+i.naturalHeight:"",
      buttons:[...f.querySelectorAll("button")].map(b=>b.textContent),st:(f.querySelector(".vw-st")||{}).textContent||"",say:f.querySelector(".vw-say").textContent}})}))`;
const VW_PICTURES_SHOWN = 'vw.renderingFrameKey===""&&[...document.querySelectorAll("#lib img")].every(i=>i.complete&&i.naturalWidth>0)';
const VW_DRAWN = (n) => VW_PICTURES_SHOWN + `&&document.querySelectorAll("#lib .vw-cover").length===${n}` +
  `&&[...document.querySelectorAll("#lib .vw-sheet")].every(s=>s.childElementCount)`;
const VW_FOLDER_DRAWN = (folder) => VW_PICTURES_SHOWN +
  `&&vwFolderInTheAddress()===${JSON.stringify(folder)}&&!!document.querySelector(${JSON.stringify(`#lib .vw-scan[data-id="${folder}"]`)})`;
const HASH_OF = (folder) => "#lib=" + encodeURIComponent(folder);
async function openTheFolder(folder) {
  await ev("location.hash=" + JSON.stringify(HASH_OF(folder)));
  await until(VW_FOLDER_DRAWN(folder), "the folder " + folder, 60000);
}
async function openTheGrid(folderCount) {
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(folderCount), "the library", 60000);
}
async function tilesOf(...folders) {
  const tiles = [];
  for (const folder of folders) {
    await openTheFolder(folder);
    tiles.push(...(await ev(TILES)));
  }
  return tiles;
}
async function clickDeleteOf(folder) {
  await openTheFolder(folder);
  await ev('document.querySelector("#lib .vw-scan .vw-del").click()');
}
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
  out.look = { phone: await look1("library-390", 390, 844), wide: await look1("library-1280", 1280, 800) };
  await cdp("Emulation.clearDeviceMetricsOverride", {}, R().sid);
  out.browse = { tiles: await tilesOf("2026-11-26_003", "2026-11-26_002", "2026-11-26_001"),
                 reads: await ev("__reads"), crumb: await ev('document.getElementById("crumb").textContent'),
                 nav: await ev('document.querySelector("nav [aria-current=page]").textContent') };
  out.look.phoneFolder = await look1("library-folder-390", 390, 844);
  out.look.wideFolder = await look1("library-folder-1280", 1280, 800);
  await cdp("Emulation.clearDeviceMetricsOverride", {}, R().sid);
  await ev("__reads.length=0");
  await ev(`(()=>{const said=window.__saidUnderFrame2=[];new MutationObserver(()=>{
    const word=document.querySelector('#lib figure[data-n="2"] .vw-say');
    if(word&&word.textContent&&word.textContent!==said.at(-1))said.push(word.textContent)}).observe(document.getElementById("vw-scans"),{subtree:true,childList:true,characterData:true})})()`);
  const during = await vwRenderFrame("2026-11-26_001", 2);
  await until(VW_FOLDER_DRAWN("2026-11-26_001"), "drawn after render", 30000);
  out.r2 = { during, said: await ev("__saidUnderFrame2"), tiles: await ev(TILES), reads: await ev("__reads"),
             scan: await ev(scanText("2026-11-26_001")) };
  out.r2.jpg = await fileB64("scans/2026-11-26_001/out/02.jpg");
  out.r2.thumb = await fileB64("scans/2026-11-26_001/out/thumbs/02.jpg");
  await ev("__reads.length=0");
  await openTheFolder("2026-11-26_002");
  await vwRenderFrame("2026-11-26_002", 1);
  await until(VW_FOLDER_DRAWN("2026-11-26_002"), "drawn after the edited raw's render", 30000);
  out.edited = { tiles: await ev(TILES), calls: await ev("window.__calls"), reads: await ev("__reads"),
                 scan: await ev(scanText("2026-11-26_002")) };
  await ev('__kit.rm("lib/scans/2026-11-26_001/out/01.jpg")');
  await openTheFolder("2026-11-26_001");
  await until(VW_FRAME_STATE_IS("2026-11-26_001", 1, "not developed"), "not developed", 30000);
  out.back = { gone: await ev(TILES) };
  await ev("__reads.length=0");
  await vwRenderFrame("2026-11-26_001", 1);
  await until(VW_FOLDER_DRAWN("2026-11-26_001"), "drawn after the render", 30000);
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
  await until(`${FRAME_2_OF_001}.then(f=>f.cmyd[0]===10)`, "C+ kept", 30000);
  await dragSlider("ed-keys", "Highlights", 0.5, 0);
  await until(`${FRAME_2_OF_001}.then(f=>f.tone[2]===-100)`, "the highlights kept", 30000);
  out.toned = { sliders: await slidersIn("ed-keys"), focus: await ev("document.activeElement.tagName") };
  await pressRealKey("ArrowUp");
  await until(`${FRAME_2_OF_001}.then(f=>f.tone[2]===-99)`, "up after a drag in the editor", 30000);
  await pressStep("ed-keys", "Highlights down");
  await until(`${FRAME_2_OF_001}.then(f=>f.tone[2]===-100)`, "a button in the editor", 30000);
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
  await scanLogTab([]);
  await ev("scanLogFlushAll()");
  out.log = await inPage(() => __log.lines("2026-11-26_001"));
  out.otherNames = await inPage(() => __log.names("2026-11-26_002"));
  await ev("edClose()");
  await until(VW_FOLDER_DRAWN("2026-11-26_001"), "the folder after the editor", 30000);
}
const FOLDERS_FAR_DOWN = Array.from({ length: 40 }, (_, i) => "2025-01-" + NN2(i + 1) + " far"),
  SPACED = "My film #1 100% done";
const COVERS = `[...document.querySelectorAll("#lib .vw-cover")].map(c=>({id:c.dataset.id,name:c.querySelector("h3").textContent,href:c.getAttribute("href"),
  words:(c.querySelector("p")||{}).textContent||"",strips:[...c.querySelectorAll(".vw-strip")].map(s=>({perRow:+s.dataset.perRow,
  columns:getComputedStyle(s).gridTemplateColumns.split(" ").length,pictures:[...s.children].map(e=>e.tagName==="IMG")}))}))`;
const CYAN_OF = (folder, n) => `__kit.texts(${JSON.stringify("lib/scans/" + folder)}).then(t=>JSON.parse(t["scan.json"]).frames.find(f=>f.n===${n}).cmyd[0])`;
async function plantTheGrid() {
  const scanned = (n, name) => V10_FRAME(n, { raw: { ...V10_RAW(n, 4), file: "raw/" + name + ".dng" }, out: { ...V10_OUT(n), file: "out/" + name + ".jpg", thumb: "out/thumbs/" + name + ".jpg" } }),
    medium = { holder: { choice: "3x6x6", type: "3x6x6", code: null, note: "" } };
  await inPage(async (far, spaced, small, second, unscanned) => {
    const J = JSON.stringify, at = "lib/scans/",
      thumb = await (await (await __kit.dirAt(at + "2026-11-26_001/out/thumbs")).getFileHandle("01.jpg")).getFile();
    await __kit.put(at + "stray.txt", "mine");
    await __kit.put(at + "2026-12-24_001/preview1.json", J(small));
    await __kit.put(at + "2026-12-24_001/preview2.json", J(second));
    await __kit.put(at + "2026-12-24_001/preview3.json", J(unscanned));
    for (const name of ["1_01", "1_02", "2_06"]) await __kit.put(at + "2026-12-24_001/out/thumbs/" + name + ".jpg", thumb);
    await __kit.put(at + "2026-12-25_001/preview1.json", J(unscanned));
    await __kit.put(at + "2026-12-23_001/preview1.json", "{broken");
    for (const folder of [spaced, ...far]) {
      await __kit.put(at + folder + "/preview1.json", J(small));
      for (const name of ["1_01", "1_02", "1_03"]) await __kit.put(at + folder + "/out/thumbs/" + name + ".jpg", thumb);
    }
  }, FOLDERS_FAR_DOWN, SPACED,
  V10_SCAN([scanned(1, "1_01"), scanned(2, "1_02"), scanned(3, "1_03"), V10_FRAME(4, { decision: "pending" })]),
  V10_SCAN([scanned(6, "2_06")], medium), V10_SCAN([V10_FRAME(7, { decision: "pending" })]));
}
async function librarygrid(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await cdp("Emulation.setDeviceMetricsOverride", { width: 1280, height: 800, deviceScaleFactor: 1, mobile: false }, R().sid);
  await openLandingAndOutputRows();
  await ev(KIT);
  await libPut(R().lib, "lib");
  await plantTheGrid();
  await ev('window.__pick="lib";libPick().then(()=>lib.state)');
  await ev(RECORD_FILE_READS);
  await ev("__reads.length=0;__listed.length=0");
  const folderCount = FOLDERS_FAR_DOWN.length + 7;
  await openTheGrid(folderCount);
  await quiet(300);
  out.covers = await ev(COVERS);
  out.say = await ev(VIEWER_SAID);
  out.reads = await ev("__reads");
  out.listed = await ev("__listed");

  const middle = FOLDERS_FAR_DOWN[20], coverOf = (folder) => `[...document.querySelectorAll("#lib .vw-cover")].find(c=>c.dataset.id===${JSON.stringify(folder)})`;
  await ev(coverOf(middle) + '.scrollIntoView({block:"center"})');
  await until(coverOf(middle) + '.querySelectorAll("img").length===3', "thumbs once near the screen", 20000);
  const scrolledTo = await ev("scrollY");
  await ev(coverOf(middle) + ".click()");
  await until(VW_FOLDER_DRAWN(middle), "the folder clicked", 30000);
  out.clicked = { hash: await ev("location.hash"), scrollY: await ev("scrollY"), heading: await ev('document.querySelector("#lib .vw-scan h2").textContent') };
  await ev("history.back()");
  await until(VW_DRAWN(folderCount) + "&&scrollY>0", "the grid scrolled back", 30000).catch(() => {});
  out.back = { hash: await ev("location.hash"), off: Math.abs((await ev("scrollY")) - scrolledTo), scrolledTo };

  await ev(coverOf(SPACED) + ".click()");
  await until(VW_FOLDER_DRAWN(SPACED), "the folder with spaces", 30000);
  await reload();
  await until("lib.state==='library'&&" + VW_FOLDER_DRAWN(SPACED), "the folder after a reload", 30000);
  await ev(KIT);
  out.reloaded = (await ev(TILES)).map((t) => [t.id, t.frames.map((f) => f.n)]);
  await ev('location.hash="#lib=not%20here"');
  await until('!!document.querySelector("#lib .vw-not-here")', "an unknown folder", 20000);
  out.unknown = { said: await ev('document.querySelector("#lib .vw-not-here").textContent'), sections: await ev('document.querySelectorAll("#lib .vw-scan").length') };
  await ev('document.querySelector("#lib .vw-not-here a").click()');
  await until(VW_DRAWN(folderCount), "the grid by the link", 30000);
  out.unknown.linkTo = await ev("location.hash");

  const edited = "2026-11-26_001", viewFrame2 = '[...document.querySelectorAll(\'#lib figure[data-n="2"] button\')].find(b=>b.textContent==="View").click()',
    whatShows = async () => ({ hash: await ev("location.hash"), editorHidden: await ev('document.getElementById("ed").hidden') });
  out.left = {};
  for (const [how, leave, there] of [
    ["close", () => ev('document.getElementById("ed-close").click()'), VW_FOLDER_DRAWN(edited)],
    ["esc", async () => key(await ev('keyFor("esc")')), VW_FOLDER_DRAWN(edited)],
    ["back", () => ev("history.back()"), VW_DRAWN(folderCount)]]) {
    await openTheGrid(folderCount);
    await openTheFolder(edited);
    await ev(viewFrame2);
    await editorReady(2);
    const before = await ev("ed.frame.cmyd[0]");
    await slideOneStep("ed-keys", "Cyan");
    await until("ed.lastSavedOrNull", "the engine took the change", 20000);
    await leave();
    await until('document.getElementById("ed").hidden&&' + there, "the page after " + how, 30000);
    await until(CYAN_OF(edited, 2) + ".then(c=>c!==" + before + ")", "the change saved", 10000).catch(() => {});
    out.left[how] = { ...(await whatShows()), added: (await ev(CYAN_OF(edited, 2))) - before };
  }

  const deleted = "2026-12-24_001";
  await openTheGrid(folderCount);
  await openTheFolder(deleted);
  await ev(`window.__api=api;api=async()=>({tasks:[{strip:"${deleted}",kind:"scan",state:"running"}]})`);
  await clickDeleteOf(deleted);
  await until("/stop it first/.test(" + VIEWER_SAID + ")", "the delete refused", 20000);
  out.refused = { hash: await ev("location.hash"), isShown: await ev(VW_FOLDER_DRAWN(deleted)) };
  await ev("api=__api");
  await deleteInTheViewer(deleted, "vw-dy");
  await until(VW_DRAWN(folderCount - 1) + "&&/deleted/.test(" + VIEWER_SAID + ")", "the grid after the delete", 30000);
  out.deleted = { hash: await ev("location.hash"), said: await ev(VIEWER_SAID) };
  await ev("history.back()");
  await sleep(1000);
  out.deleted.back = await ev("location.hash");
  await cdp("Emulation.clearDeviceMetricsOverride", {}, R().sid);
}
async function recentorder(out) {
  await openScanLogLibrary([]);
  const RECENT = 'recentShow().then(()=>[...document.querySelectorAll("#recent a")].map(a=>decodeURIComponent(a.hash.slice(3))))';
  await inPage(async (scan) => {
    const put = (folder, record, created) => __kit.put("lib/scans/" + folder + "/" + record, JSON.stringify({ ...scan, created }));
    for (let day = 1; day <= 10; day++) {
      const date = "2026-12-" + String(day).padStart(2, "0");
      await put(date + "_001", "preview1.json", date + "T10:00:00");
    }
    await put("2024 Lisbon", "preview1.json", "2024-05-01T10:00:00");
    await put("2024 Lisbon", "preview2.json", "2026-12-26T10:00:00");
    await __kit.put("lib/scans/zz unreadable/preview1.json", "{broken");
  }, V10_SCAN([V10_FRAME(1, { decision: "pending" })]));
  out.recent = await ev(RECENT);
  await ev('ls("last","");location.hash="#settings"');
  await sleep(300);
  await ev('location.hash=""');
  const CONTINUES = '(document.querySelector("#cont a")||{}).textContent';
  await until(CONTINUES + '==="2024 Lisbon"', "continue", 20000).catch(() => {});
  out.continues = await ev(CONTINUES);
  await inPage(async () => {
    const { id, scan } = await libLatest("2026-12-01_001");
    scan.frames[0].cmyd = [4, 0, 0, 0];
    await scanWrite(id, scan, false);
  });
  out.editedRecord = await ev('libLatest("2026-12-01_001").then(r=>r.scan.frames[0].cmyd[0])');
  out.recentAfterAnEdit = await ev(RECENT);
  await inPage(async () => {
    for (let n = 1; n <= 10; n++) await __kit.rm("lib/scans/2026-12-" + String(n).padStart(2, "0") + "_001");
  });
  out.withTheUnreadable = await ev(RECENT);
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
  await ev("vwShow()");
  await until(VW_FOLDER_DRAWN("2026-11-26_001") + "&&" + VW_FRAME_STATE_IS("2026-11-26_001", 2, "not developed"), "frame 2 not developed", 30000);
  out.before = await ev(TILES);
  out.beforeRawsShown = await ev(VW_RAWS_SHOWN);
  out.beforeSay = await ev('document.getElementById("vw-say").textContent');
  await ev(HIDE_DNGS_AS_ANDROID_CHROME_DOES);
  await ev("vwShow()");
  await until(VW_FOLDER_DRAWN("2026-11-26_001") + "&&" + VW_RAWS_SHOWN + "&&" + VW_FRAME_STATE_IS("2026-11-26_001", 1, "raw missing"),
              "the raws hidden", 30000);
  out.hidden = { tiles: await ev(TILES), say: await ev('document.getElementById("vw-say").textContent') };
  await ev(PICK_THE_LIBRARY_WITH_THE_OLDER_PICKER);
  await until(VW_FOLDER_DRAWN("2026-11-26_001") + "&&!(" + VW_RAWS_SHOWN + ")&&" + VW_FRAME_STATE_IS("2026-11-26_001", 1, "developed"),
              "the raws read from the older picker", 30000);
  out.picked = { tiles: await ev(TILES), say: await ev('document.getElementById("vw-say").textContent') };
  await ev(PICK_FILES_WITHOUT_THEIR_FOLDERS);
  await until(VW_FOLDER_DRAWN("2026-11-26_001") + '&&document.getElementById("vw-say").textContent.startsWith("nothing from this library")',
              "the second pick refused", 30000);
  out.repicked = { tiles: await ev(TILES), say: await ev('document.getElementById("vw-say").textContent') };
  await vwRenderFrame("2026-11-26_001", 2);
  await until(VW_FOLDER_DRAWN("2026-11-26_001"), "drawn after the render from picked raws", 30000);
  out.rendered = await ev(TILES);
}

const SECTIONS = `Object.fromEntries([...document.querySelectorAll("#lib .vw-scan")].map(s=>[s.dataset.id,{
  frames:[...s.querySelectorAll("figure")].map(f=>[f.dataset.scan,+f.dataset.n]),
  notes:[...s.querySelectorAll("p.note:not(.vw-unknown)")].map(p=>p.textContent),
  unknown:[...s.querySelectorAll(".vw-unknown")].map(p=>p.textContent)}]))`;
async function sectionsOf(...folders) {
  const sections = {};
  for (const folder of folders) {
    await openTheFolder(folder);
    Object.assign(sections, await ev(SECTIONS));
  }
  return sections;
}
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
  out.sections = await sectionsOf("My film.preview2", "2026-12-24_001");
  await ev('vwSay("2026-12-24_001.preview2/7","said to preview 2")');
  out.said = await ev('[...document.querySelectorAll("#lib figure")].filter(f=>f.querySelector(".vw-say").textContent).map(f=>[f.dataset.scan,+f.dataset.n])');
  await ev('window.__api=api;api=async()=>({tasks:[{strip:"2026-12-24_001.preview2",kind:"scan",state:"queued"}]})');
  await clickDeleteOf("2026-12-24_001");
  await until('/stop it first/.test(document.getElementById("vw-say").textContent)', "delete refused");
  out.deleteRefused = await ev('document.getElementById("vw-say").textContent');
  await ev("api=window.__api");
  await clickDeleteOf("2026-12-24_001");
  await until('document.getElementById("vw-dlg").open', "the question");
  out.deleteAsks = await ev('document.getElementById("vw-dq").textContent');
  await ev('document.getElementById("vw-dy").click()');
  await until(VW_DRAWN(1), "deleted", 30000);
  out.foldersAfterDelete = (await ev('__kit.dirs("lib/scans")')).filter((d) => d.split("/").length === 2).map((d) => d.slice(0, -1));
}
const FAIL_READS_OF = (path, errorName) => `(()=>{const F=FileSystemFileHandle.prototype,gf=window.__getFile||(window.__getFile=F.getFile);
  F.getFile=async function(){const p=await (await navigator.storage.getDirectory()).resolve(this);
    if(p&&p.join("/")===${JSON.stringify(path)})throw new DOMException("no read",${JSON.stringify(errorName)});return gf.call(this)}})()`;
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
  out.sections = await sectionsOf("A", "B", "C");
  await ev(FAIL_READS_OF("lib/scans/A/preview2.json", "NotAllowedError"));
  out.permissionLost = await ev(said('libLatest("A").then(r=>r.id)'));
  await ev("FileSystemFileHandle.prototype.getFile=window.__getFile");
  await ev("vwShow()");
  await ev('window.__api=api;api=async()=>({tasks:[{strip:"B",kind:"scan",state:"running"},{strip:"C.preview2",kind:"scan",state:"queued"}]})');
  const answered = 'document.getElementById("vw-dlg").open||/^delete C|deleted C/.test(document.getElementById("vw-say").textContent)';
  await clickDeleteOf("C");
  await until(answered, "the live task's answer");
  out.refused = await ev('document.getElementById("vw-say").textContent');
  if (await ev('document.getElementById("vw-dlg").open')) await ev('document.getElementById("vw-dn").click()');
  await ev("api=window.__api;vwShow()");
  await quiet(300);
  out.asked = "deleted before";
  if (!(await ev('[...document.querySelectorAll("#lib .vw-scan")].some(s=>s.dataset.id==="C")'))) return;
  await clickDeleteOf("C");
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
  out.hiddenShown = (await tilesOf("D"))[0].frames.map((f) => f.state);
  await clickDeleteOf("D");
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
  await clickDeleteOf("E");
  await until('document.getElementById("vw-dlg").open||/deleted E/.test(document.getElementById("vw-say").textContent)', "the unreadable record's question");
  out.askedWithNoReadableRecord = await ev(question);
}
const SHA_OF_FOLDER_FILES = (folder) => `(async()=>{const r={},walk=async(d,at)=>{for await(const [n,h] of d.entries())
  if(h.kind==="directory")await walk(h,at+n+"/");else if(!${IS_THE_SCAN_LOG_WRITTEN_AT_ANY_TIME}(n))r[at+n]=[...new Uint8Array(await crypto.subtle.digest("SHA-256",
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
  await keepAScanOfPreview1(out.folder);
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
const keepAScanOfPreview1 = (folder, frame = 1) => ev("libFolder(" + JSON.stringify(folder) + ").then(d=>d.getDirectoryHandle('out',{create:true}))" +
  ".then(d=>d.getFileHandle('1_" + NN2(frame) + ".jpg',{create:true})).then(()=>0)");
const TASKS_OF = (strip) => 'api("/api/tasks").then(({tasks})=>tasks.filter(t=>t.strip===' + JSON.stringify(strip) + ').map(t=>[t.kind,t.frames]))';
const STORED_STREAMS_OF = (strip) => 'SD.list(' + JSON.stringify(strip) + ',true).then(l=>l.map(([name])=>name))';
const recordNow = async (folder, name) => JSON.parse(await ev(RECORD_OF(folder, name)));
async function emptypreview(out) {
  const first = out.folder, second = first + ".preview2",
    folders = () => ev(SCAN_FOLDERS),
    files = (folder) => ev(SHA_OF_FOLDER_FILES(folder));
  await previewEnd();
  await ev("countdownMs=300");
  await pick(6);
  await key("x");
  await confirmFrame(1);
  await until("framesWithDngInLibrary.includes(1)&&" + NOTHING_OPEN, "frame 1 written", 120000);
  await ev(WR_IDLE);
  await until(ADD_ENABLED, "add scan on", 20000);
  await quiet();
  await click("add");
  await previewOpened(second);
  await until(ADD_ENABLED, "add scan on after preview 2", 20000);
  await confirmFrame(8);
  await until('task&&task.kind==="scan"&&task.srv==="running"', "frame 8 scanning", 60000);
  await click("stop");
  await until(NOTHING_LIVE + "&&" + markIs(8, "retry"), "frame 8 stopped", 60000);
  await ev(COUNTDOWN_NEVER_ENDS);
  await quiet();
  out.before = await files(first);
  out.recordBefore = await recordNow(first, "preview2.json");
  out.tasksBefore = await ev(TASKS_OF(second));

  await ev('location.hash=""');
  await until(LANDING_SHOWN, "landing");
  await reload();
  await pressScanOnTheScanScreen();
  await until("cur&&openScanId===cur&&openScanId!==" + JSON.stringify(second), "another folder", 30000);
  await previewEnd();
  out.foldersAfterAReloadedScan = await folders();
  out.filesAfterAReloadedScan = await files(first);

  await ev('location.hash="lib"');
  await until('!document.getElementById("lib").hidden&&document.getElementById("vw-scans").textContent.includes(' + JSON.stringify(first) + ')', "library", 30000);
  await ev('location.hash=' + JSON.stringify("s=" + first));
  await previewOpened(second);
  await until(ADD_ENABLED, "add scan on in the first folder", 30000);
  await quiet();
  out.foldersAfterLooking = await folders();
  await click("add");
  await until("!startingScan&&openScanId===" + JSON.stringify(second) + "&&openScan.created!==" + JSON.stringify(out.recordBefore.created), "preview 2 replaced", 30000);
  await previewOpened(second);
  await until("!!openScan.detected", "the new preview is saved", 30000);
  await quiet();
  out.numbers = await ev(countsOf);
  out.labels = await labels();
  out.after = await files(first);
  out.recordAfter = await recordNow(first, "preview2.json");
  out.tasksAfter = await ev(TASKS_OF(second));
  out.streamsAfter = await ev(STORED_STREAMS_OF(second));
  await ev("scanLogFlushAll()");
  out.log = await ev(`libFolder(${JSON.stringify(first)}).then(d=>d.getFileHandle("scan.log")).then(libText)`);
  out.oldRecordRefused = await errOf("scanWrite(" + JSON.stringify(second) + "," + JSON.stringify(out.recordBefore) + ",false)");
  await reload();
  await previewOpened(second);
  out.labelsAfterAReload = await labels();
  out.said = await rst();
  const scansIn = (records) => records + ".then(l=>l.filter(r=>r.kind==='scan').map(r=>r.frame))";
  out.scansTheServerRemembers = await ev(scansIn('api("/api/ledger").then(l=>ledgerRecordsOf(' + JSON.stringify(second) + ",l))"));
  out.scansTheReviewCounts = await ev(scansIn("ledgerOf(" + JSON.stringify(second) + ")"));

  await until(ADD_ENABLED, "idle before New scan", 30000);
  await pressScanOnTheScanScreen();
  await until("cur&&openScanId===cur&&openScanId!==" + JSON.stringify(second), "a third folder", 30000);
  await previewEnd();
  await until("!!openScan.detected", "the third preview is saved", 30000);
  await quiet();
  out.third = await ev("location.hash.slice(3)");
  out.firstAfterScan = await files(first);
  await until(ADD_ENABLED, "idle before the last SCAN", 30000);
  await pressScanOnTheScanScreen();
  await until("cur&&openScanId===cur&&!cur.startsWith(" + JSON.stringify(out.third) + ")", "a fourth folder", 30000);
  await previewEnd();
  out.foldersAtTheEnd = await folders();
  out.oldRecordPutBack = await ev(`(async()=>{
    const id=${JSON.stringify(first + ".preview1")},place=await libPlace(id),dir=await libFolder(place.folder),
      old=JSON.parse(await libText(await dir.getFileHandle(place.record)));
    old.schema=10;for(const f of old.frames)f.cmyd=[2,0,-1,4];
    await libWrite(dir,place.record,JSON.stringify(old));
    const {undo}=await recordReplace({...place,id},{...old,schema:11,created:"2026-01-02T03:04:05"},lib.dir);
    await undo();
    const now=JSON.parse(await libText(await dir.getFileHandle(place.record)));
    return {schema:now.schema,isTheOldOne:now.created===old.created,cmyd:now.frames[0].cmyd}})()`);
}
async function stoppreview(out) {
  out.scanScreenLine = await ev(SCAN_SCREEN_LINE);
  const f = out.folder;
  await ev(COUNTDOWN_NEVER_ENDS);
  await keepAScanOfPreview1(out.folder);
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
  out.log = await linesOfTheScanLog(f);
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
  await keepAScanOfPreview1(out.folder);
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
  out.logs = { W: await linesOfTheScanLog("W") };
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
  for (const folder of ["T", "U", "X"]) out.logs[folder] = await linesOfTheScanLog(folder);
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
  if(__posts==="never arrives"){window.__tasksSaidOnce=window.__tasksLeft||null;throw new TypeError("no answer")}
  if(__posts==="refuse")return new Response('{"error":"refused by the test"}',{status:400});
  await f0(u,o);throw new TypeError("the answer was lost")}})()`;
const SCAN_FOLDERS = "lib.dir.getDirectoryHandle('scans').then(libList).then(m=>[...m.keys()].sort())";
async function addrefused(out) {
  await previewEnd();
  await keepAScanOfPreview1(out.folder);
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
  await keepAScanOfPreview1("A", 97);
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
  await ev("cancelStart();rescan.clear();tasksPosted.length=0;for(const f of openScan.frames)Object.assign(f,{raw:null,decision:'pending'});" +
    "for(const f of frames)dec[f.n]='pending';framesWithDngInLibrary.length=0;jobs()");
  await until(AGAIN_OFFERED, "Retry preview offered", 20000);
  await ev("window.__heldAsk=new Promise(y=>window.__answerAsk=y);0");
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
  await ev('openScan.frames.find(x=>x.n===2).decision="confirmed";dec[2]="confirmed";tasksPosted.length=0;__posts="count";window.__redo=redo;' +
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
  const only = f + ".preview1", record = () => recordNow(f, "preview1.json"),
    refused = async (posts) => {
      const before = await ev(SHA_OF_FOLDER_FILES(f));
      await until(ADD_ENABLED, "buttons on before a refusal", 20000);
      await ev("window.__tasksLeft=" + JSON.stringify([{ id: 97, strip: only, kind: "scan", state: "failed", frames: [1] }]) +
        ";__posts=" + JSON.stringify(posts) + ';st("")');
      await click("add");
      await until('!startingScan&&document.getElementById("rst").textContent', "the start is over", 30000);
      return { cur: await ev("cur"), said: await rst(), isAsBefore: JSON.stringify(await ev(SHA_OF_FOLDER_FILES(f))) === JSON.stringify(before) };
    };
  await quiet();
  await ev(REFUSE_POSTS);
  out.refused = await refused("refuse");
  await quiet();
  out.neverArrived = await refused("never arrives");
  await quiet();
  await until(ADD_ENABLED, "buttons on again", 20000);
  const createdBefore = (await record()).created;
  await ev('__posts="no answer"');
  await click("add");
  await until("!startingScan&&window.__isServerSilent", "the start is over", 30000);
  await until("openScanId===cur&&stripWhoseReviewHandlesItsQueue===cur", "a review open", 30000);
  await quiet();
  out.silent = { cur: await ev("cur"), files: await jsons(), said: await rst(), isReplaced: (await record()).created !== createdBefore,
                 streams: await ev(STORED_STREAMS_OF(only)) };
  await ev("window.__isServerSilent=0;addButtonShow()");
  await until(ADD_ENABLED, "buttons on again", 20000);
  await ev(`window.__fail=async n=>{if(/preview1\\.json$/.test(n))window.__isRecordWritten=1};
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
  await keepAScanOfPreview1(out.folder);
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
    orientNewPreviewFramesOrNull=n=>new Promise(y=>window.__frameFound=()=>y([{n:n[0],rotate:90}]));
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
  await keepAScanOfPreview1(out.folder);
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
  out.saidOfDmax = await ev(`(async()=>{
    const found=[];
    for(const head of ["px=666\\nbin=1\\nppi=3460\\nline_period=146\\n","px=667\\nbin=1\\nppi=3460\\nline_period=2\\n"]){
      const before=logLines.length;
      await dmaxFromFreshScan(${DMAX_CAL},head);
      found.push(logLines.slice(before).filter(l=>/dmax/i.test(l)));
    }
    return found})()`);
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

const DF_SAY = 'document.getElementById("df-say")';
const clickInDetermineFocus = id => ev(`document.getElementById("${id}").click()`);
const REFUSE_THE_SWEEP_AT_6300_PPI = `(()=>{const f0=window.fetch;
  window.fetch=(u,o)=>String(u)==="/api/tasks"&&o&&o.method==="POST"&&/"ppi":6300/.test(o.body)
    ?Promise.resolve(new Response('{"error":"refused by the test"}',{status:500})):f0(u,o)})()`;
const LEFT_BEHIND = `(async()=>({live:(await api("/api/tasks")).tasks.filter(t=>!ended(t.state)).length,
  scans:(await api("/api/tasks")).tasks.filter(t=>t.kind==="scan").length,
  spools:(await SD.strips()).includes(DF_STRIP),library:(await libFoldersLastNameFirst()).folders.map(f=>f.name)}))()`;
async function determineFocusEnds() {
  await until("!dfRun", "determine focus ended", 240000);
  return { said: await ev(DF_SAY + ".textContent"), err: await ev(DF_SAY + '.classList.contains("err")'),
    ...(await serverFocusTxtAndMap()), left: await ev(LEFT_BEHIND) };
}
async function determinefocus(out) {
  await landWithALibrary();
  await ev('location.hash="#settings"');
  await until('!document.getElementById("settings").hidden && !document.getElementById("df-start").disabled', "setup screen");
  await ev('api("/api/focusmap",{method:"PUT",body:"24x217 4000 offset -350 3 20261114\\n"})');
  await clickInDetermineFocus("df-start");
  out.determined = await determineFocusEnds();
  out.posted = await ev("tasksPosted");
  await ev('api("/api/focusmap",{method:"PUT",body:"24x217 4000 offset -350 3 20261114\\n"})');
  out.before = await serverFocusTxtAndMap();
  await clickInDetermineFocus("df-start");
  await until('/at 1500 ppi/.test(' + DF_SAY + ".textContent)", "the first sweep", 120000);
  out.whileItRuns = await ev('({start:document.getElementById("df-start").disabled,cancel:document.getElementById("df-cancel").hidden,mayQueue:mayQueueFrames()})');
  await clickInDetermineFocus("df-cancel");
  out.cancelled = await determineFocusEnds();
  await ev(REFUSE_THE_SWEEP_AT_6300_PPI);
  await clickInDetermineFocus("df-start");
  out.failed = await determineFocusEnds();
}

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
const MICROCODE_UPLOAD_SHOWN = `(()=>{const lockOf=button=>({locked:button.disabled,why:button.title,
    said:[...button.closest("section,#mc-set").querySelectorAll(".mc-why")].map(note=>note.textContent)}),
  button=document.getElementById(mcStepShowing?"mc-pick":"mc-replace"),risky=document.querySelector(".mc-risk button");
  return {...lockOf(button),unverifiedOffered:risky?!risky.disabled:null}})()`;
const microcodeUploadOnce = (condition, what, ms = 60000) =>
  until(`(()=>{const shown=${MICROCODE_UPLOAD_SHOWN};return (${condition})&&shown})()`, what, ms);
const SYNTHETIC_MICROCODE_FILE = `new File([Uint8Array.from({length:65536},(_,i)=>((i*7+3)^(i>>8))&255)],"MICROCOD.3XX")`;
const postMicrocodePastThePagesLock = () => ev(`(async()=>{const r=await fetch("/setup/microcode?unverified="+encodeURIComponent("I UNDERSTAND THE RISK, CONTINUE UPLOADING UNVERIFIED SCANNER FIRMWARE"),
  {method:"POST",headers:H({"Content-Type":"application/octet-stream"}),body:${SYNTHETIC_MICROCODE_FILE}});return {status:r.status,error:(await r.json()).error||""}})()`);
const queueAPreview = () => ev('post("/api/tasks",{strip:"lock",kind:"preview",name:"strip",then:"home",holder:"24x217"}).then(()=>0)');
const clearTheQueue = () => ev('api("/api/tasks?state=queued",{method:"DELETE"}).then(()=>0)');
async function microcodelock(out) {
  await cdp("Page.navigate", { url: R().url }, R().sid);
  await until('typeof mcStepShowing!=="undefined" && mcStepShowing && ctl()', "microcode step");
  out.stepFree = await microcodeUploadOnce("!shown.locked", "the step takes a file");
  await queueAPreview();
  await queueAPreview();
  out.stepQueued = await microcodeUploadOnce('shown.locked && shown.why.includes("queued")', "locked while a job waits for the scanner");
  out.serverWhileQueued = await postMicrocodePastThePagesLock();
  await ev(`(()=>{const dropped=new DataTransfer();dropped.items.add(${SYNTHETIC_MICROCODE_FILE});
    document.getElementById("mc").dispatchEvent(new DragEvent("drop",{dataTransfer:dropped,bubbles:true,cancelable:true}))})()`);
  await clearTheQueue();
  out.stepCleared = await microcodeUploadOnce("!shown.locked", "free once the queue is empty");
  await ev(`(()=>{const input=document.getElementById("mc-file"),picked=new DataTransfer();
    picked.items.add(${SYNTHETIC_MICROCODE_FILE});input.files=picked.files;input.dispatchEvent(new Event("change"))})()`);
  await until('document.querySelector(".mc-risk input")', "the risk is asked");
  await ev('(()=>{const typed=document.querySelector(".mc-risk input");typed.value=document.querySelector(".mc-risk code").textContent;typed.oninput()})()');
  out.riskFree = await microcodeUploadOnce("shown.unverifiedOffered", "the unverified upload is offered");
  await queueAPreview();
  out.riskQueued = await microcodeUploadOnce('shown.locked && shown.why.includes("queued")', "locked again");
  await clearTheQueue();
  await microcodeUploadOnce("!shown.locked && shown.unverifiedOffered", "offered again");
  await ev('document.querySelector(".mc-risk button").click()');
  out.sending = await microcodeUploadOnce("shown.locked", "locked while the file is on its way");
  await ev('fetch("/_proxy/let-the-microcode-through")');
  await until("!mcStepShowing", "the scanner runs its microcode");
  await ev('location.hash="#settings"');
  await until('!document.getElementById("settings").hidden', "setup screen");
  out.setupFree = await microcodeUploadOnce("!shown.locked", "setup takes a file");
  await scanOneWindow("w01", 60000, 1);
  out.setupScanning = await microcodeUploadOnce("shown.locked", "locked while a scan runs");
  out.setupScanned = await microcodeUploadOnce("!shown.locked", "free once the scan ended", 120000);
  await ev('fetch("/_proxy/scanner-takes-a-microcode")');
  out.serverWhileFree = await postMicrocodePastThePagesLock();
  out.setupUploading = await microcodeUploadOnce("shown.locked", "locked while the scanner takes a microcode");
  await ev('fetch("/_proxy/scanner-took-the-microcode").then(()=>watchQ())');
  out.setupUploaded = await microcodeUploadOnce("!shown.locked", "free once the scanner took it");
}
async function nogpu(out) {
  out.scanFile = await ev(SCAN_JSON);
  await previewEnd();
  await onlyFrame1();
  await until('framesWithDngInLibrary.includes(1) && [...stripTasksById.values()].every(j=>j.closed)', "frame 1 written", 240000);
  await ev(WR_IDLE);
  out.scanEnd = await scanNow();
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
async function whiteclipped(out) {
  await scanLogTab([]);
  await previewEnd();
  await inPage((sentence) => {
    const post = W.postMessage.bind(W);
    window.__whiteChecks = [];
    window.__answerWhiteCheck = (id) => W.onmessage({ data: { id, r: sentence } });
    W.postMessage = (m, transferred) => {
      if (m?.op !== "whiteCheck") return post(m, transferred);
      window.__whiteChecks.push({ calBytes: m.a[0].length, head: m.a[1] });
      setTimeout(() => window.__answerWhiteCheck(m.id));
    };
  }, WHITE_CLIPPED);
  await ev("countdownMs=300");
  const saved = async (n) => {
    await until("framesWithDngInLibrary.includes(" + n + ")&&!rescan.has(" + n + ")&&[...stripTasksById.values()].every((j)=>j.closed)", "frame " + n + " scanned", 180000);
    await ev(WR_IDLE);
  };
  const seen = async () => {
    await scanLogWritten();
    return { said: await ev('document.getElementById("qsw").textContent'), isBad: await ev('document.getElementById("qsw").classList.contains("err")'),
             checks: await ev("window.__whiteChecks"), log: await scanLogNow() };
  };
  const scanLogWritten = () => inPage((id) => scanLogFlush(id), out.strip);
  await pick(1);
  await key("Enter");
  await saved(1);
  await quiet();
  out.clipped = await seen();
  await ev('window.__answerWhiteCheck=(id)=>W.onmessage({data:{id,err:"refused by the test"}})');
  await pick(2);
  await key("Enter");
  await saved(2);
  await quiet();
  out.refused = await seen();
  await ev("window.__answerWhiteCheck=(id)=>{window.__unanswered=id}");
  await ev("rescan.add(1);maybeStart()");
  await saved(1);
  out.unanswered = await seen();
  await inPage((sentence) => W.onmessage({ data: { id: window.__unanswered, r: sentence } }), WHITE_CLIPPED);
  await quiet();
  out.answeredLate = await seen();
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
  out.isHolderOffered = await ev(HOLDER_OFFERED_TO_PREVIEW_AGAIN);
  if (R().holder === "auto") await previewAgainWithAPickedHolder(out);
}
const HOLDER_OFFERED_TO_PREVIEW_AGAIN = '(e=>!!e&&e.checkVisibility()&&e.options.length>1)(document.getElementById("againholder"))';
const pickHolderToPreviewAgain = (holder) =>
  ev(`(()=>{const e=document.getElementById("againholder");e.value=${JSON.stringify(holder)};e.dispatchEvent(new Event("change"))})()`);
async function previewAgainWithAPickedHolder(out) {
  await until(HOLDER_OFFERED_TO_PREVIEW_AGAIN, "the holders offered", 30000);
  out.offered = await ev('[...document.getElementById("againholder").options].map(o=>[o.value,o.textContent])');
  out.pickedFirst = await ev('document.getElementById("againholder").value');
  out.folder = await ev("location.hash.slice(3)");
  out.ppiOnTheRefusal = (await scanNow()).ppi;
  await pickHolderToPreviewAgain("24x217");
  await until(scanHas('s.holder.choice==="24x217"'), "the pick saved");
  await ev("scanLogFlushAll()");
  await reload();
  await until(HOLDER_OFFERED_TO_PREVIEW_AGAIN + "&&" + AGAIN_OFFERED, "the holders offered after a reload", 90000);
  await ev(KEEP_THE_TASKS_POSTED);
  out.pickedAfterAReload = await ev('document.getElementById("againholder").value');
  await pickHolderToPreviewAgain("3x6x6");
  await pickHolderToPreviewAgain("24x217");
  await ev('document.getElementById("again").click()');
  await previewEnd();
  await until(scanHas('s.holder.type==="24x217"'), "the holder saved");
  await quiet();
  out.isHolderOfferedAfterThePreview = await ev(HOLDER_OFFERED_TO_PREVIEW_AGAIN);
  out.focusMapHolder = await ev("focusMapHolderType");
  out.tasksPosted = await ev("tasksPosted");
  out.scanFile = await scanNow();
  await ev("scanLogFlushAll()");
  out.scanLog = await linesOfTheScanLog(out.folder);
}
const SHA_OF_PREVIEW_FILES = (folder) => `(async()=>{const r={},raw=await (await libFolder(${JSON.stringify(folder)})).getDirectoryHandle("raw");
  for await(const [n,h] of raw.entries())if(n.startsWith("preview"))r[n]=[...new Uint8Array(await crypto.subtle.digest("SHA-256",
  await (await h.getFile()).arrayBuffer()))].map(x=>x.toString(16).padStart(2,"0")).join("");return r})()`;
async function againMode(out) {
  releaseGatedStream();
  await previewEnd();
  out.previewFilesBefore = await ev(SHA_OF_PREVIEW_FILES(out.folder));
  await until("openScan && openScan.proxy", "the first preview's file named");
  out.proxyBefore = await ev("openScan.proxy");
  await again(out);
  await until('openScan && openScan.proxy && openScan.proxy !== ' + JSON.stringify(out.proxyBefore), "the second preview's file named", 30000);
  out.previewFilesAfter = await ev(SHA_OF_PREVIEW_FILES(out.folder));
  out.proxyAfter = await ev("openScan.proxy");
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden', "landing");
  await ev('location.hash="s="+encodeURIComponent(' + JSON.stringify(out.strip) + ')');
  await until('cur && openScanId === cur && frames.length > 0 && pvImg', "reopened", 30000);
  await until("openScan && openScan.proxy", "the scan reopened", 30000);
  out.proxyReopened = await ev("openScan.proxy");
  await ev(START_THE_SCAN_LOG(false));
  out.scanLog = await linesOfTheScanLog(out.folder);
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
  out.log = await linesOfTheScanLog(out.folder);
  out.scanTasks = await ev('api("/api/tasks").then(q=>q.tasks.filter(x=>x.kind==="scan").map(x=>[x.frames,x.state]))');
}
const HOLD_THE_STEP_WITH_BOTH_SCANS_DONE_UNTIL_THE_REVIEW_FOLLOWS = `(()=>{window.__stepsHeld=0;
  const post=Worker.prototype.postMessage;
  Worker.prototype.postMessage=function(m,t){
    if(__stepsHeld||m.op!=="queue"||m.a[0]!=="step")return post.call(this,m,t);
    const {q,reviewed}=JSON.parse(m.a[1]),scans=q.tasks.filter(x=>x.kind==="scan");
    if(reviewed||scans.length!==2||scans.some(x=>x.state!=="done"))return post.call(this,m,t);
    __stepsHeld++;
    const w=this,look=setInterval(()=>{
      if(stripWhoseReviewHandlesItsQueue!==cur)return;
      clearInterval(look);post.call(w,m,t)},5)}})()`;
async function reloadstepheld(out) {
  await cdp("Page.addScriptToEvaluateOnNewDocument", { source: HOLD_THE_STEP_WITH_BOTH_SCANS_DONE_UNTIL_THE_REVIEW_FOLLOWS }, R().sid);
  await reloadmidscan(out);
  out.stepsHeld = await ev("__stepsHeld");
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
  out.log = await linesOfTheScanLog(f);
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
const ANOTHER_DEVICE_CLAIMS = () => fetch(new URL("/api/session", R().url), { method: "POST" }).then(async (r) => ({ code: r.status, ...(await r.json()) }));
const SESSION_ALIVE_MS_OF_IDLECONTROL = 4000;
async function refusalsOfAnotherDeviceFor(ms) {
  const refusals = new Set();
  for (const end = pageMs() + ms; pageMs() < end; await sleep(300)) {
    const { code, error } = await ANOTHER_DEVICE_CLAIMS();
    refusals.add(code + " " + (error || ""));
  }
  return [...refusals].sort();
}
async function claimOnceTheControllerIsIdle() {
  for (const askedFrom = pageMs(); pageMs() < askedFrom + 60000; await sleep(100)) {
    const { code, token } = await ANOTHER_DEVICE_CLAIMS();
    if (code !== 200) continue;
    const listening = new AbortController();
    await fetch(new URL("/api/tasks/events?token=" + token, R().url), { signal: listening.signal });
    return { waitedMs: pageMs() - askedFrom, hangUp: () => listening.abort() };
  }
  throw new Error("control was never free");
}
async function idlecontrol(out) {
  const id = out.folder + ".preview1", idleMs = SESSION_ALIVE_MS_OF_IDLECONTROL,
    WATCHES = "!ctl()&&!document.getElementById('vw').hidden";
  await previewEnd();
  await quiet();
  await ev("cancelStart()");
  const other = await claimOnceTheControllerIsIdle();
  await until(WATCHES + "&&/only watches/.test(document.getElementById('rst').textContent)", "the page only watches", 20000);
  out.saidOnceDisplaced = await rst();
  await key("Enter");
  await until("/^another device controls/.test(document.getElementById('rst').textContent)", "Confirm refused", 10000);
  out.refused = await ev("({ctl:ctl(),takeOver:!document.getElementById('vw').hidden})");
  await sleep(idleMs + 1000);
  await ev("dispatchEvent(new PointerEvent('pointerdown'));dispatchEvent(new Event('focus'))");
  await sleep(1000);
  out.isClickingAroundTakingControl = await ev("ctl()");
  await click("ok");
  await until("ctl()&&openScanId===" + JSON.stringify(id) + "&&stripWhoseReviewHandlesItsQueue===cur&&frames.length===6", "in control with the frames back", 60000);
  await quiet();
  other.hangUp();

  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(1);
  await until("!!cancelCountdown", "the countdown", 20000);
  out.duringTheCountdown = await refusalsOfAnotherDeviceFor(2 * idleMs);
  await ev("countdownMs=300;maybeStart()");
  await until("framesWithDngInLibrary.includes(1)&&" + NOTHING_OPEN, "frame 1 written", 120000);
  await ev('window.__savingEnds=new Promise(y=>window.__endSaving=y);window.__fail=async n=>{if(n.endsWith("/1_02.dng"))await __savingEnds};countdownMs=300');
  await confirmFrame(2);
  await until("writersByWindowTask.size&&lastQ.tasks.length&&lastQ.tasks.every(t=>ended(t.state))&&" + `SD.wholes(${JSON.stringify(id)}).then(w=>w.some(x=>x[0].startsWith("w02")))`, "frame 2 scanned, not saved", 120000);
  out.whileSaving = await refusalsOfAnotherDeviceFor(2 * idleMs);
  await ev('window.__lostTellings=0;window.__fetch=window.fetch;window.fetch=(u,o)=>String(u).includes("unfinished=0")&&!__lostTellings++?Promise.reject(new TypeError("lost")):__fetch(u,o)');
  await ev("__endSaving()");
  await until("framesWithDngInLibrary.includes(2)&&" + NOTHING_OPEN, "frame 2 written", 60000);
  await ev(WR_IDLE);
  out.landed = await ev("framesWithDngInLibrary");
  await quiet();

  const third = await claimOnceTheControllerIsIdle();
  out.tellingsOfTheEnd = await ev("__lostTellings");
  await until(WATCHES, "the page only watches again", 20000);
  await ev('location.hash=""');
  await until(LANDING_SHOWN + "&&" + SCAN_CLICK_IS_OVER, "the Scan screen", 30000);
  await until('document.getElementById("holder").options.length>1', "the holders", 20000);
  await pickHolder("24x217");
  await click("scan");
  await until(SCAN_CLICK_IS_OVER, "the press is over", 20000);
  out.scanRefused = await ev('({said:document.getElementById("st").textContent,takeOver:!document.getElementById("vw").hidden})');
  await sleep(idleMs + 1000);
  await click("scan");
  await until("ctl()&&cur&&openScanId===cur&&cur!==" + JSON.stringify(id) + "&&!!pvOpen()", "a new preview in control", 60000);
  out.isInControlOfTheNewPreview = await ev("ctl()");
  third.hangUp();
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
  await keepAScanOfPreview1("B");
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
const SCAN_LOG_KIT = `(()=>{
  const fileOf = async (folder, name = "scan.log") => (await (await __kit.dirAt("lib/scans/" + folder)).getFileHandle(name)).getFile();
  const bytesOf = async (folder, name) => new Uint8Array(await (await fileOf(folder, name)).arrayBuffer());
  const lines = async (folder, name) => (await ft("logRead", await bytesOf(folder, name))).split("\\n").filter(Boolean).map((l) => JSON.parse(l));
  const names = async (folder) => {
    const found = [];
    for await (const name of (await __kit.dirAt("lib/scans/" + folder)).keys()) found.push(name);
    return found.sort();
  };
  const fail = { createWritable: () => false, write: () => false, close: () => "", closing: () => {}, closed: () => {}, getFile: () => false };
  const isLog = (handle) => handle.name.startsWith("scan") && handle.name.endsWith(".log");
  const P = FileSystemFileHandle.prototype, createWritable = P.createWritable, getFile = P.getFile;
  P.createWritable = async function (options) {
    if (!isLog(this)) return createWritable.call(this, options);
    if (fail.createWritable()) throw new DOMException("no writer", "InvalidStateError");
    const writable = await createWritable.call(this, options), write = writable.write, close = writable.close;
    writable.write = async (what) => {
      if (fail.write()) throw new DOMException("disk full", "QuotaExceededError");
      return write.call(writable, what);
    };
    writable.close = async () => {
      const how = await fail.close();
      if (how === "unwritten") {
        await writable.abort();
        throw new DOMException("not swapped", "AbortError");
      }
      const closing = close.call(writable);
      fail.closing();
      await closing;
      await fail.closed();
      if (how === "written") throw new DOMException("swapped all the same", "AbortError");
    };
    return writable;
  };
  P.getFile = async function () {
    if (isLog(this) && fail.getFile()) throw new DOMException("unreadable", "NotReadableError");
    return getFile.call(this);
  };
  const failNothing = () => Object.assign(fail, { createWritable: () => false, write: () => false, close: () => "", closing: () => {}, closed: () => {}, getFile: () => false });
  window.__log = { bytesOf, lines, names, fail, failNothing };
})()`;
async function scanLogTab(folders, s = R().sid) {
  await ev(KIT, s);
  await ev(SCAN_LOG_KIT, s);
  await ev(`Promise.all(${JSON.stringify(folders)}.map((folder)=>__kit.dirAt("lib/scans/"+folder))).then(()=>0)`, s);
}
const inTab = (s, fn, ...args) => ev("(" + fn.toString() + ")(..." + JSON.stringify(args) + ")", s);
async function reopenedScanLogTab(folders, s = R().sid) {
  await reload(s);
  await until("lib.state==='library'", "library open", 20000, s);
  await scanLogTab(folders, s);
}
const PLANT_A_SCAN_LOG_LIBRARY = async () => {
  await __kit.put("lib/library.json", '{"format": "flextight-library", "schema": 1}\n');
  await __kit.dirAt("lib/scans");
  await libPick();
};
async function openScanLogLibrary(folders) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  await inPage(PLANT_A_SCAN_LOG_LIBRARY);
  await scanLogTab(folders);
}
async function secondScanLogTab() {
  const b = await newTabWithOwnSession();
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", b, false);
  await cdp("Page.navigate", { url: R().url }, b);
  await until("typeof scanLog==='function'&&lib.state==='library'", "the second tab's library", 30000, b);
  await scanLogTab([], b);
  return b;
}
async function scanlogwriter(out) {
  await openScanLogLibrary(["reopen", "tabs", "fails", "token", "previews", "gone", "discarded", "cut", "mapped", "big"]);
  out.golden = await inPage(() => {
    const first = scanLogBlock(1, 1798103137100), second = scanLogBlock(2, 1798103140000),
      crop = { t: 1798103137100, topic: "focus.crop", fields: { frame: 2, offset: -259, sharpness: 0.162416 }, causes: [] },
      chosen = { t: 1798103137420, topic: "focus.chosen", fields: { frame: 2, offset: -49 }, causes: [crop] },
      decided = { t: 1798103139990, topic: "frame.decided", fields: { frame: 2, to: "confirmed", ok: true }, causes: [chosen] },
      parts = [SCAN_LOG_FILE_START, first.begin(), first.line(crop), first.line(chosen), second.begin(), second.line(decided)];
    return parts.map((part) => [...part].map((b) => b.toString(16).padStart(2, "0")).join("")).join("");
  });
  out.causesNotEarlier = await inPage(async () => {
    const block = scanLogBlock(3, 1000),
      line = (topic, ...ids) => block.line({ t: 1000, topic, fields: {}, causes: ids.map(([block, line]) => ({ id: { block, line } })) }),
      parts = [SCAN_LOG_FILE_START, block.begin(), line("first"), line("itself", [3, 2], [3, 1]), line("later", [3, 9], [2, 9]), line("after")];
    return (await ft("logRead", scanLogBytesJoined(parts))).trim().split("\n").map((l) => JSON.parse(l)).map((l) => [l.topic, l.cause ?? null]);
  });

  await inPage(async () => {
    await scanLogStart("reopen", true);
    scanLog("reopen", "a.first", { frame: 3, n: 1 });
    scanLog("reopen", "a.second", { n: 2 });
    await scanLogFlush("reopen");
  });
  await reopenedScanLogTab([]);
  out.reopened = await inPage(async () => {
    const early = scanLog("reopen", "a.second", { n: 3 });
    await scanLogStart("reopen", false);
    const isEarlyTheLatest = scanLogLatest("reopen", "a.second") === early;
    const byTopic = scanLogLatest("reopen", "a.first"), byFrame = scanLogLatest("reopen", "a.first", 3);
    scanLog("reopen", "a.third", {}, [byTopic]);
    scanLog("reopen", "a.fourth", {}, [byFrame, null, undefined]);
    await scanLogFlush("reopen");
    return { isEarlyTheLatest, lines: await __log.lines("reopen"), none: [scanLogLatest("reopen", "a.first", 4), scanLogLatest("reopen", "b")] };
  });

  const b = await secondScanLogTab(),
    writeFifty = async (tab) => {
      await scanLogStart("tabs", false);
      for (let n = 0; n < 50; n++) {
        const line = scanLog("tabs", "tab.line", { tab, n }, [window.__last]);
        window.__last = line;
        if (n % 5 === tab) await scanLogFlush("tabs");
      }
      await scanLogFlush("tabs");
    };
  await Promise.all([inPage(writeFifty, 0), inTab(b, writeFifty, 1)]);
  out.tabs = await inPage(() => __log.lines("tabs"));

  out.fails = await inPage(async () => {
    const texts = [document.body.innerText];
    let failuresLeft = 3;
    window.__fail = async (name) => {
      if (name.endsWith("/scan.log") && failuresLeft-- > 0) throw new Error("no room");
    };
    await scanLogStart("fails", true);
    for (let n = 0; n < 4; n++) {
      scanLog("fails", "f.line", { n });
      scanLog("fails", "f.next", { n }, [scanLogLatest("fails", "f.line")]);
      await scanLogFlush("fails");
      texts.push(document.body.innerText);
    }
    window.__fail = async () => {};
    return { lines: await __log.lines("fails"), sameText: texts.every((text) => text === texts[0]) };
  });

  out.token = await inPage(async () => {
    const before = sessionToken;
    sessionToken = "s3cr3tt0ken";
    await scanLogStart("token", true);
    const inside = { deep: ["x " + sessionToken] };
    scanLog("token", "t.line", { path: "/api/x?token=" + sessionToken + "&a=1", said: "is " + sessionToken, inside,
      other: 'token=another" token=third end', [sessionToken]: 1 });
    sessionToken = before;
    inside.deep.push("changed later");
    await scanLogFlush("token");
    return { text: new TextDecoder().decode(await __log.bytesOf("token")), lines: await __log.lines("token") };
  });

  out.previews = await inPage(async () => {
    const one = "previews.preview1", two = "previews.preview2";
    await __kit.put("lib/scans/previews/preview1.json", "{}");
    scanLog(one, "p.early", {});
    const starts = [scanLogStart(one, true), scanLogStart(two, false)];
    const whileStarting = scanLog(two, "p.starting", {});
    await Promise.all(starts);
    const cause = scanLog(one, "p.one", { frame: 1 });
    await scanLogFlush(one);
    scanLog(two, "p.two", {}, [cause, whileStarting]);
    scanLog(two, "p.frames", { frames: [2, 3] });
    await scanLogFlush(one);
    return { lines: await __log.lines("previews"), names: await __log.names("previews"),
             latest: scanLogLatest(one, "p.frames", 3) === scanLogLatest(two, "p.frames") };
  });

  out.gone = await inPage(async () => {
    const folders = async () => {
      const found = [];
      for await (const name of (await __kit.dirAt("lib/scans")).keys()) found.push(name);
      return found;
    };
    await scanLogStart("gone", true);
    scanLog("gone", "g.line", {});
    await __kit.rm("lib/scans/gone");
    await scanLogFlush("gone");
    const left = await folders();
    await scanLogStart("discarded", true);
    scanLog("discarded", "g.line", {});
    const writing = scanLogFlush("discarded");
    scanLog("discarded", "g.late", {});
    await scanLogDiscard("discarded");
    await __kit.rm("lib/scans/discarded");
    scanLog("discarded", "g.after", {});
    await scanLogFlushAll();
    await writing;
    return { left, leftAfterDiscard: await folders(), latest: scanLogLatest("gone", "g.line") };
  });

  out.mapped = await inPage(async () => {
    await scanLogStart("mapped", true);
    for (const focus_map of ["map A", "map A", "unknown", "map A", "map B", "map B"]) {
      scanLog("mapped", "start.scan", { focus_map });
      await scanLogFlush("mapped");
    }
    return (await __log.lines("mapped")).map(({ id, focus_map, cause }) => ({ id, map: focus_map, cause: cause ?? null }));
  });
  out.big = await inPage(async () => {
    const block = scanLogBlock(1, 1000), control = "\u0001".repeat(64),
      fields = Object.fromEntries(Array.from({ length: 4000 }, (_, n) => ["f" + n, control])),
      parts = [SCAN_LOG_FILE_START, block.begin()];
    for (let n = 0; n < 24; n++) parts.push(block.line({ t: 1000, topic: "b.line", fields, causes: [] }));
    const bytes = scanLogBytesJoined(parts);
    await __kit.put("lib/scans/big/scan.log", new Blob([bytes]));
    const why = await ft("logRead", bytes).then(() => "", (e) => e.message);
    await scanLogStart("big", false);
    scanLog("big", "b.more", {});
    await scanLogFlush("big");
    const { lines, end } = await ft("logIndex", await __log.bytesOf("big"));
    return { why, names: await __log.names("big"), lines, end };
  });
  out.manyScans = await inPage(() => {
    for (let n = 0; n < 150; n++) scanLog("scan of long ago " + n, "m.line", {});
    const kept = [...scanLogsNotStarted.keys()];
    return { count: kept.length, last: kept.at(-1) };
  });

  await inPage(async () => {
    await scanLogStart("cut", true);
    scanLog("cut", "c.first", {});
    scanLog("cut", "c.last", { said: "cut ".repeat(500) });
    await scanLogFlush("cut");
    const bytes = await __log.bytesOf("cut");
    await __kit.put("lib/scans/cut/scan.log", new Blob([bytes.subarray(0, bytes.length - 3)]));
  });
  await reopenedScanLogTab([]);
  out.cutOff = await inPage(async () => {
    await scanLogStart("cut", false);
    scanLog("cut", "c.x", {});
    await scanLogFlush("cut");
    return { lines: await __log.lines("cut"), end: (await ft("logIndex", await __log.bytesOf("cut"))).end };
  });
}
async function scanlogframes(out) {
  await openScanLogLibrary(["boxes"]);
  out.boxes = await inPage(() => {
    frames = [{ n: 2, x: 1.5, y: 2, w: 30, h: 40 }, { n: 5, x: 50, y: 2, w: 30, h: 41 }];
    return { all: frameBoxes(), some: frameBoxes([5, 9]), none: frameBoxes([]) };
  });
  out.changed = await inPage(() => ({
    differing: changedBoxes({ 1: [0, 0, 10, 10], 2: [20, 0, 10, 10], 3: [40, 0, 10, 10] },
                            { 1: [0, 0, 10, 10], 2: [20, 0, 10, 11], 4: [60, 0, 10, 10] }),
    same: changedBoxes({ 1: [0, 0, 10, 10] }, { 1: [0, 0, 10, 10] }) }));
  out.latest = await inPage(async () => {
    openScanId = "boxes";
    const seen = [], see = (entry) => seen.push(latestBoxLine(1) === entry);
    see(null);
    await scanLogStart("boxes", true);
    const line = (topic, frame) => scanLog("boxes", topic, { frame });
    see(line("frame.detected", 1));
    const move = (frame, from, to) => {
      const moving = actionTaken("frame.moved", { frame }),
        moved = moving.done({ from: [from], to: [to] });
      boxesAreSetBy(moved, "boxes", [frame]);
      return moved;
    };
    see(move(1, 1, 2));
    actionTaken("frame.moved", { frame: 1 }).notDone({ refused: "no" });
    const changed = line("frame.changed", 1);
    line("frame.decided", 1);
    line("frame.moved", 2);
    see(changed);
    await scanLogFlush("boxes");
    see(changed);
    see(move(1, 2, 3));
    for (let n = 0; n < 9; n++) line("frame.colour", 1);
    line("frame.moved", 3);
    line("frame.detected", 3);
    line("frame.detected", 4);
    await scanLogFlush("boxes");
    line("frame.changed", 4);
    await scanLogFlush("boxes");
    return { seen, unknown: latestBoxLine(9), elsewhere: latestBoxLine(1, "another scan") };
  });
  await reopenedScanLogTab([]);
  out.reopened = await inPage(async () => {
    await scanLogStart("boxes", false);
    const readBack = [1, 2, 3, 4].map((n) => (latestBoxLine(n, "boxes") || { topic: null }).topic),
      detected = scanLog("boxes", "frame.detected", { frame: 1 }),
      isNewerThanTheFile = latestBoxLine(1, "boxes") === detected;
    await scanLogFlush("boxes");
    const isNewerOnceWritten = latestBoxLine(1, "boxes") === detected;
    scanLog("boxes", "after", {}, [2, 3, 4].map((n) => latestBoxLine(n, "boxes")));
    await scanLogFlush("boxes");
    return { readBack, isNewerThanTheFile, isNewerOnceWritten, lines: await __log.lines("boxes") };
  });
}
async function scanlogtrouble(out) {
  await openScanLogLibrary(["closing", "values", "refused", "malformed", "late", "twins", "denied", "timed", "nolocks",
                            "replaced", "many", "short", "deleting", "deleting2", "storm", "numbered"]);
  out.closing = await inPage(async () => {
    await scanLogStart("closing", true);
    const log = [];
    for (const how of ["written", "unwritten", "written and unreadable", "unwritten and unreadable", ""]) {
      let isUnreadable = false;
      __log.fail.close = () => {
        isUnreadable = how.endsWith("unreadable");
        return how.split(" ")[0];
      };
      __log.fail.getFile = () => isUnreadable;
      scanLog("closing", "c.line", { how }, [log.at(-1)]);
      log.push(scanLogLatest("closing", "c.line"));
      await scanLogFlush("closing");
      __log.failNothing();
    }
    return __log.lines("closing");
  });

  out.values = await inPage(async () => {
    await scanLogStart("values", true);
    const cycle = { name: "ring" }, deep = [];
    cycle.itself = cycle;
    let at = deep;
    for (let n = 0; n < 20000; n++) at = at[0] = [];
    const nine = { a: { b: { c: { d: { e: { f: { g: { h: { i: 1 } } } } } } } } },
      revoked = Proxy.revocable({}, {});
    revoked.revoke();
    const given = { nan: NaN, infinite: -Infinity, big: 2 ** 60, edge: -(2 ** 53), minus: -0, small: 127, next: 128, below: -1,
      half: 0.5, call: () => 1, symbol: Symbol("s"), bigint: 12n, cycle, deep, nine, revoked: revoked.proxy, bare: Object.create(null),
      left: undefined, holes: [undefined, , 1], error: new TypeError("why"), bytes: new Uint8Array([1, 200]), lone: "\ud800",
      long: "€".repeat(40000), longKey: { ["k".repeat(65)]: "v" }, words: "w".repeat(64), text: "w".repeat(65),
      get thrown() { throw new Error("no"); } };
    scanLog("values", "v.line", given);
    scanLog("values", "v".repeat(70), { ["€".repeat(30)]: 1 });
    scanLog("values", null, null, null);
    scanLog("values", "v.causes", 7, 7);
    scanLog("values", "v.causes", "text", [7, {}, "1.1", { id: { block: 1, line: 1 } }]);
    scanLog(undefined, undefined);
    for (let n = 0; n < 5000; n++) scanLog("values", "v.word", { word: "word " + n });
    await scanLogFlush("values");
    const lines = await __log.lines("values");
    return { first: lines[0], longBytes: new TextEncoder().encode(lines[0].long).length, rest: lines.slice(1, 5),
             words: lines.slice(5).every((line, n) => line.word === "word " + n), count: lines.length };
  });

  out.refused = await inPage(async () => {
    await __kit.put("lib/scans/refused/scan.log", "not a log at all");
    const start = [...SCAN_LOG_FILE_START];
    await __kit.put("lib/scans/refused/scan_2.log", new Blob([new Uint8Array([...start, 16, 0])]));
    await scanLogStart("refused", false);
    const first = scanLog("refused", "r.line", { n: 1 });
    await scanLogFlush("refused");
    scanLog("refused", "r.line", { n: 2 }, [first]);
    await scanLogFlush("refused");
    return { names: await __log.names("refused"), lines: await __log.lines("refused", "scan_3.log"),
             firstText: new TextDecoder().decode(await __log.bytesOf("refused")), secondBytes: (await __log.bytesOf("refused", "scan_2.log")).length };
  });

  out.numbered = await inPage(async () => {
    const other = "lib/scans/numbered/",
      write = async (n) => {
        await scanLogStart("numbered", false);
        scanLog("numbered", "n.line", { n });
        await scanLogFlush("numbered");
        for (const log of [...scanLogs]) if (log.folder === "numbered") scanLogDrop(log);
      },
      nsOf = async (name) => (await __log.lines("numbered", name)).filter((l) => l.topic === "n.line").map((l) => l.n);
    await __kit.put(other + "scan.log", "not a log at all");
    await write(1);
    await __kit.put(other + "scan.log", new Blob([SCAN_LOG_FILE_START]));
    await write(2);
    await __kit.rm(other + "scan.log");
    await write(3);
    await __kit.put(other + "scan_10.log", "not a log at all");
    await write(4);
    return { names: await __log.names("numbered"), second: await nsOf("scan_2.log"), eleventh: await nsOf("scan_11.log") };
  });

  out.late = await inPage(async () => {
    const lines = [];
    for (let n = 0; n < 1200; n++) lines.push(scanLog("late", "l.line", { n }, [lines.at(-1)]));
    await scanLogFlush("late");
    const before = await __log.names("late");
    await scanLogStart("late", false);
    await scanLogFlush("late");
    return { before, lines: await __log.lines("late") };
  });

  out.twins = await inPage(async () => {
    const lib1 = lib.dir, lib2 = await __kit.dirAt("lib2");
    await __kit.dirAt("lib2/scans/twins");
    await scanLogStart("twins", true);
    const first = scanLog("twins", "w.first", {});
    lib.dir = lib2;
    scanLog("twins", "w.still first", {});
    const started = scanLogStart("twins", true);
    scanLog("twins", "w.second", {}, [first]);
    lib.dir = lib1;
    await started;
    await scanLogFlushAll();
    const second = await ft("logRead", new Uint8Array(await (await (await (await __kit.dirAt("lib2/scans/twins")).getFileHandle("scan.log")).getFile()).arrayBuffer()));
    return { first: await __log.lines("twins"), second: second.trim().split("\n").map((l) => JSON.parse(l)) };
  });

  out.denied = await inPage(async () => {
    await scanLogStart("denied", true);
    window.__perm[0] = "prompt";
    const requested = window.__requested;
    scanLog("denied", "d.line", {});
    await scanLogFlush("denied");
    const names = await __log.names("denied");
    window.__perm[0] = "granted";
    await scanLogFlush("denied");
    return { names, asked: window.__requested - requested, lines: await __log.lines("denied") };
  });

  out.nolocks = await inPage(async () => {
    Object.defineProperty(navigator, "locks", { configurable: true, value: undefined });
    await scanLogStart("nolocks", true);
    scanLog("nolocks", "n.line", {});
    await scanLogFlush("nolocks");
    delete navigator.locks;
    return { lines: await __log.lines("nolocks"), isBack: !!navigator.locks };
  });

  out.replaced = await inPage(async () => {
    await scanLogStart("replaced", true);
    scanLog("replaced", "o.before", {});
    await scanLogFlush("replaced");
    await __kit.rm("lib/scans/replaced");
    await __kit.dirAt("lib/scans/replaced");
    scanLog("replaced", "o.after", {}, [scanLogLatest("replaced", "o.before")]);
    await scanLogFlush("replaced");
    return { lines: await __log.lines("replaced"), latest: scanLogLatest("replaced", "o.before") };
  });

  out.many = await inPage(async () => {
    await scanLogStart("many", true);
    __log.fail.createWritable = () => true;
    let tenth = null;
    for (let n = 0; n < 50010; n++) {
      const line = scanLog("many", "m.line", { n });
      if (n === 10) tenth = line;
    }
    await scanLogFlush("many");
    scanLog("many", "m.line", { n: 50010 }, [tenth]);
    __log.failNothing();
    await scanLogFlush("many");
    const lines = await __log.lines("many");
    return { count: lines.length, first: lines[0], last: lines.slice(-3) };
  });

  out.deleting = await inPage(async () => {
    await scanLogStart("deleting.preview1", true);
    await scanLogStart("deleting2", true);
    await scanLogFlushAll();
    let letWrite, isWriting;
    const writing = new Promise((resolve) => (isWriting = resolve)), gate = new Promise((resolve) => (letWrite = resolve));
    window.__fail = async (name) => {
      if (!name.endsWith("deleting/scan.log")) return;
      isWriting();
      await gate;
      throw new Error("no room");
    };
    scanLog("deleting.preview1", "e.line", {});
    scanLog("deleting2", "e.kept", {});
    const flushed = scanLogFlush("deleting.preview1");
    await writing;
    const over = [], discarded = scanLogDiscard("deleting").then(() => over.push("discarded"));
    await scanLogFlush("deleting2");
    over.push("written");
    letWrite();
    await Promise.all([flushed, discarded]);
    window.__fail = async () => {};
    scanLog("deleting.preview1", "e.after", {});
    await scanLogFlushAll();
    const sizes = [];
    for (const name of await __log.names("deleting")) sizes.push((await __log.bytesOf("deleting", name)).length);
    return { over, sizes, kept: (await __log.lines("deleting2")).length };
  });

  const timed = await ev("Date.now()");
  await inPage(async () => {
    await scanLogStart("timed", true);
    scanLog("timed", "t.line", {});
  });
  await until('__log.lines("timed").then((l)=>l.length===1,()=>false)', "the timed write", 20000);
  out.timedMs = (await ev("Date.now()")) - timed;
  await inPage(() => {
    scanLog("timed", "t.hidden", {});
    Object.defineProperty(document, "visibilityState", { configurable: true, get: () => "hidden" });
    document.dispatchEvent(new Event("visibilitychange"));
    delete document.visibilityState;
  });
  await until('__log.lines("timed").then((l)=>l.length===2)', "the write when hidden", 7000);
  await inPage(() => {
    scanLog("timed", "t.leaving", {});
    dispatchEvent(new Event("pagehide"));
  });
  await until('__log.lines("timed").then((l)=>l.length===3)', "the write when leaving", 7000);

  out.actors = await inPage(() => {
    const seen = [actedBy(), asActor("key", () => asActor("page", actedBy) + actedBy())];
    try { asActor("pointer", () => { throw new Error("x"); }); } catch { seen.push("thrown"); }
    return [...seen, actedBy(), reviewLog("x.line", {})];
  });

  const b = await secondScanLogTab(),
    storm = async (tab) => {
      let seed = 7 + tab;
      const chance = (part) => (seed = (seed * 48271) % 2147483647) / 2147483647 < part;
      let isUnreadable = false;
      __log.fail.createWritable = () => chance(0.15);
      __log.fail.write = () => chance(0.15);
      __log.fail.close = () => {
        isUnreadable = chance(0.3);
        return chance(0.2) ? "written" : chance(0.2) ? "unwritten" : "";
      };
      __log.fail.getFile = () => {
        const was = isUnreadable;
        isUnreadable = false;
        return was || chance(0.05);
      };
      const ids = ["storm.preview1", "storm.preview2"];
      await Promise.all(ids.map((id) => scanLogStart(id, false)));
      let last = null;
      const flushes = [];
      for (let n = 0; n < 150; n++) {
        last = scanLog(ids[n % 2], "s.line", { tab, n }, [last]);
        if (chance(0.3)) flushes.push(scanLogFlush(ids[n % 2]));
        if (chance(0.3)) await new Promise((resolve) => setTimeout(resolve, 1));
      }
      await Promise.all(flushes);
      __log.failNothing();
      await scanLogFlushAll();
      await scanLogFlushAll();
    };
  await inPage(() => __kit.put("lib/scans/storm/preview1.json", "{}"));
  await Promise.all([inPage(storm, 0), inTab(b, storm, 1)]);
  out.storm = await inPage(async () => ({ lines: await __log.lines("storm"), names: await __log.names("storm"),
    end: (await ft("logIndex", await __log.bytesOf("storm"))).end }));
}

async function scanlogdiscard(out) {
  await openScanLogLibrary(["held", "stuck", "closing", "again", "dead", "restart", "between", "paused", "sizes", "notoken", "stays"]);
  await inPage(() => {
    window.__gate = () => {
      const gate = {};
      gate.open = new Promise((resolve) => (gate.letGo = resolve));
      return gate;
    };
    window.__timed = async (work) => {
      const from = performance.now();
      await work;
      return performance.now() - from;
    };
  });
  out.held = await inPage(async () => {
    const gate = __gate(), isHeld = __gate();
    navigator.locks.request("scan-log:held", () => (isHeld.letGo(), gate.open));
    await isHeld.open;
    await scanLogStart("held", true);
    scanLog("held", "h.line", {});
    const flushed = scanLogFlush("held");
    await new Promise((resolve) => clockAfter(100, resolve));
    const ms = await __timed(scanLogDiscard("held"));
    gate.letGo();
    await flushed;
    await navigator.locks.request("scan-log:held", () => {});
    return { ms, names: await __log.names("held") };
  });

  out.stuck = {};
  for (const where of ["write", "closed"])
    out.stuck[where] = await inPage(async (where) => {
      const gate = __gate(), isStuck = __gate(), stay = () => (isStuck.letGo(), gate.open);
      if (where === "write") window.__fail = async (name) => { if (name.endsWith("stuck/scan.log")) await stay(); };
      else __log.fail.closed = stay;
      await scanLogStart("stuck", true);
      scanLog("stuck", "k.old", {});
      const flushed = scanLogFlush("stuck");
      await isStuck.open;
      const ms = await __timed(scanLogDiscard("stuck"));
      let whyNotRemoved = "";
      await __kit.rm("lib/scans/stuck").catch((e) => (whyNotRemoved = e.name));
      const before = [];
      for await (const name of (await __kit.dirAt("lib/scans")).keys()) before.push(name);
      gate.letGo();
      await flushed;
      window.__fail = async () => {};
      __log.failNothing();
      const after = [];
      for await (const name of (await __kit.dirAt("lib/scans")).keys()) after.push(name);
      const names = await __log.names("stuck");
      return { ms, whyNotRemoved, isBack: after.includes("stuck") && !before.includes("stuck"), names };
    }, where);
  out.tooLate = {};
  for (const [folder, meanwhile] of [["late", "nothing"], ["newer", "a newer start"], ["foreign", "another file"], ["empty", "nothing"]])
    out.tooLate[folder] = await inPage(async (folder, meanwhile) => {
      const gate = __gate(), isStuck = __gate(), path = "lib/scans/" + folder;
      await __kit.dirAt(path);
      if (folder === "empty") await __kit.put(path + "/scan.log", "");
      __log.fail.closed = () => (isStuck.letGo(), gate.open);
      await scanLogStart(folder, true);
      scanLog(folder, "k.late", {});
      const flushed = scanLogFlush(folder);
      await isStuck.open;
      await scanLogDiscard(folder);
      __log.failNothing();
      const before = await __log.names(folder);
      let newer = null;
      if (meanwhile === "a newer start") {
        await scanLogStart(folder, true);
        scanLog(folder, "k.newer", {});
        newer = scanLogFlush(folder);
      }
      if (meanwhile === "another file") await __kit.put(path + "/scan.log", "not ours");
      gate.letGo();
      await Promise.all([flushed, newer]);
      const names = await __log.names(folder);
      return { before, names, topics: meanwhile === "a newer start" ? (await __log.lines(folder)).map((l) => l.topic) : null };
    }, folder, meanwhile);

  out.closing = await inPage(async () => {
    let discarded = null;
    __log.fail.closing = () => (discarded = discarded || scanLogDiscard("closing"));
    await scanLogStart("closing", true);
    scanLog("closing", "c.line", {});
    const flushed = scanLogFlush("closing");
    await flushed;
    await discarded;
    __log.failNothing();
    const size = (await __log.bytesOf("closing")).length;
    scanLog("closing", "c.after", {});
    await scanLogFlushAll();
    return { topics: (await __log.lines("closing")).map((l) => l.topic), isSame: size === (await __log.bytesOf("closing")).length };
  });

  out.again = await inPage(async () => {
    await __kit.put("lib/scans/again/preview1.json", "{}");
    scanLog("again.preview2", "a.waited", {});
    await scanLogStart("again.preview1", true);
    scanLog("again.preview1", "a.old", {});
    const second = scanLogStart("again.preview3", false);
    scanLog("again.preview3", "a.old too", {});
    const discarded = scanLogDiscard("again");
    scanLogFolderIsGone("again");
    const starts = ["again.preview1", "again.preview2", "again.preview3"].map((id) => scanLogStart(id, true));
    for (const n of [1, 2, 3]) scanLog("again.preview" + n, "a.new", { n });
    await Promise.all([second, discarded, ...starts]);
    await scanLogFlushAll();
    return (await __log.lines("again")).map((l) => [l.topic, l.n, l.preview]);
  });

  out.sameName = await inPage(async () => {
    const one = "again2.preview1", two = "again2.preview2", other = "again20.preview1",
      saysOnceASecond = (scanId, n) => scanLogOnceASecond(scanId, "a.repeated", "the same", { n }),
      keptOf = (scanId) => [scanNotStartedLastWhy.has(scanId), scanLogSettings.has(scanId), scansWhosePreviewWePosted.has(scanId),
        linesThatSetABox.has(boxKey(scanId, 1)), focusProbes.has(scanId + "/7"), [...scanLogRepeats.keys()].some((key) => key.includes(scanId)),
        scanLogTaskOf(1, "task of " + scanId).scanId === scanId];
    await __kit.put("lib/scans/again2/preview1.json", "{}");
    await scanLogStart(one, true);
    for (const id of [one, two, other]) {
      scanNotStartedSay(id, "an old reason");
      scanLogSettings.set(id, { dir: lib.dir, written: Promise.resolve("") });
      scansWhosePreviewWePosted.add(id);
      boxesAreSetBy(scanLog(id, "a.box", {}), id, [1]);
      focusProbeOf(id, 7);
      saysOnceASecond(id, "old");
      saysOnceASecond(id, "old");
      scanLogTaskOf(1, "task of " + id).scanId = id;
    }
    await scanLogDiscardAnd(async () => {}, "again2");
    const kept = { one: keptOf(one), two: keptOf(two), other: keptOf(other) };
    await __kit.rm("lib/scans/again2");
    for (const id of ["again2", one, two]) scanLog(id, "develop.failed", { why: "of the deleted scan" });
    scanLogCountDropped(one, 3);
    const known = [one, two].map((id) => scanLogLatest(id, "develop.failed"));
    await __kit.put("lib/scans/again2/preview1.json", "{}");
    const started = scanLogStart(one, true);
    scanLog(one, "a.new", { n: 1 });
    saysOnceASecond(one, "new");
    scanLog(two, "a.added", { n: 2 });
    await started;
    await scanLogStart(two, false);
    await new Promise((resolve) => clockAfter(1300, resolve));
    await scanLogFlushAll();
    const otherLines = scanLogsNotStarted.get(other).waiting.length;
    return { kept, known, otherLines, lines: (await __log.lines("again2")).map((l) => [l.topic, l.n, l.preview]) };
  });

  out.stays = await inPage(async () => {
    const one = "stays.preview1", two = "stays.preview2";
    await __kit.put("lib/scans/stays/preview1.json", "{}");
    await scanLogStart(one, true);
    await scanLogStart(two, false);
    const cause = scanLog(one, "s.written", { n: 1 });
    await scanLogFlush(one);
    scanLog(one, "s.waiting", { n: 2 }, [cause]);
    scanLog(two, "s.waiting", { n: 3 });
    const why = await scanLogDiscardAnd(async () => {
      scanLog(one, "s.meanwhile", { n: 4 });
      throw new DOMException("no writing", "NotAllowedError");
    }, "stays").then(() => "", (e) => e.name);
    scanLog(two, "s.later", { n: 5 });
    await scanLogFlush(one);
    await scanLogFlush(two);
    return { why, names: await __log.names("stays"), lines: (await __log.lines("stays")).map((l) => [l.topic, l.n, l.preview]) };
  });

  out.dead = await inPage(async () => {
    const gate = __gate(), isAsked = __gate(), P = FileSystemHandle.prototype, { isSameEntry } = P;
    await scanLogStart("dead", true);
    scanLog("dead", "d.old", {});
    await __kit.rm("lib/scans/dead");
    P.isSameEntry = async function (other) {
      const answer = await isSameEntry.call(this, other);
      isAsked.letGo();
      await gate.open;
      return answer;
    };
    const old = lib.dir;
    lib.dir = await __kit.dirAt("lib");
    const started = scanLogStart("dead", true);
    await isAsked.open;
    await Promise.all([...scanLogs].filter((log) => log.folder === "dead").map(scanLogWrite));
    await __kit.dirAt("lib/scans/dead");
    P.isSameEntry = isSameEntry;
    gate.letGo();
    await started;
    lib.dir = old;
    scanLog("dead", "d.new", {});
    await scanLogFlush("dead");
    return (await __log.names("dead")).length ? (await __log.lines("dead")).map((l) => l.topic) : [];
  });

  out.restart = await inPage(async () => {
    await __kit.put("lib/scans/restart/preview1.json", "{}");
    const [one, two] = ["restart.preview1", "restart.preview2"];
    await scanLogStart(one, true);
    await scanLogStart(two, false);
    const first = scanLog(one, "r.first", {});
    await scanLogFlush(one);
    lib.dir = await __kit.dirAt("lib");
    const P = FileSystemHandle.prototype, { isSameEntry } = P;
    P.isSameEntry = async function (other) {
      await new Promise((resolve) => clockAfter(500, resolve));
      return isSameEntry.call(this, other);
    };
    const started = scanLogStart(one, false), known = scanLogLatest(one, "r.first");
    const cause = scanLog(one, "r.one", { n: 1 }, [known]);
    scanLog(two, "r.two", { n: 2 }, [cause]);
    await scanLogFlush(two);
    await started;
    P.isSameEntry = isSameEntry;
    await scanLogFlush(one);
    return { isKnown: known === first, lines: await __log.lines("restart") };
  });

  out.between = await inPage(async () => {
    await __kit.put("lib/scans/between/preview1.json", "{}");
    const [one, two] = ["between.preview1", "between.preview2"], opened = __gate(), isOpening = __gate(), placed = __gate(),
      place = libPlace, P = FileSystemFileHandle.prototype, { createWritable } = P;
    await scanLogStart(one, true);
    scanLog(one, "b.one", {});
    P.createWritable = async function (options) {
      isOpening.letGo();
      await opened.open;
      return createWritable.call(this, options);
    };
    const flushed = scanLogFlush(one);
    await isOpening.open;
    libPlace = async (...asked) => (await placed.open, place(...asked));
    const started = scanLogStart(two, false), cause = scanLog(two, "b.two", {});
    scanLog(one, "b.three", {}, [cause]);
    const flushedLater = scanLogFlush(one);
    opened.letGo();
    await flushed;
    placed.letGo();
    libPlace = place;
    const first = (await __log.lines("between")).map((l) => l.topic);
    await flushedLater;
    P.createWritable = createWritable;
    const lines = await __log.lines("between");
    await started;
    return { first, lines };
  });

  out.paused = await inPage(async () => {
    const waits = [], after = clockAfter, block = scanLogBlock;
    let blocks = 0;
    await scanLogStart("paused", true);
    clockAfter = (ms, run) => (ms >= 8000 && waits.push(ms), after(ms, run));
    scanLogBlock = (...a) => (blocks++, block(...a));
    __log.fail.createWritable = () => true;
    scanLog("paused", "p.line", {});
    for (let n = 0; n < 6; n++) await scanLogFlush("paused");
    __log.failNothing();
    const whileFailing = blocks;
    await scanLogFlush("paused");
    scanLog("paused", "p.line", {});
    clockAfter = after;
    scanLogBlock = block;
    await scanLogFlush("paused");
    return { waits, whileFailing, topics: (await __log.lines("paused")).map((l) => l.topic) };
  });

  out.sizes = await inPage(async () => {
    await scanLogStart("sizes", true);
    let shared = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10];
    for (let n = 0; n < 30; n++) shared = Array(10).fill(shared);
    const numbers = Array.from({ length: 1500 }, (_, n) => n);
    scanLog("sizes", "z.list", { numbers });
    scanLog("sizes", "z.typed", { long: new Float32Array(1001), short: new Uint8Array(1000) });
    scanLog("sizes", "z.object", { o: Object.fromEntries(numbers.map((n) => ["k" + n, n])) });
    scanLog("sizes", "z.nested", { a: numbers.slice(0, 990), b: { c: [1, 2, 3], d: numbers.slice(0, 20), e: 1 }, frame: 4 });
    scanLog("sizes", "z.shared", { shared });
    scanLog("sizes", "z.fields", Object.fromEntries(numbers.map((n) => ["f" + n, n])));
    await scanLogFlush("sizes");
    return __log.lines("sizes");
  });

  out.notoken = await inPage(async () => {
    const before = sessionToken;
    sessionToken = "";
    await scanLogStart("notoken", true);
    scanLog("notoken", "n.line", { said: "abc", path: "?token=&a" });
    sessionToken = before;
    await scanLogFlush("notoken");
    return __log.lines("notoken");
  });
}

const SCAN_LOG_GOLDEN_HEX = "76646c6f6700010a020701ccf6b1baaa34010a666f6375732e63726f7001056672616d6501066f6666736574010973686172706e65737303050003010203100f00008203850404f46e2c280ccac43f010c666f6375732e63686f73656e030404020102110780050102820361020702a08db2baaa34010d6672616d652e6465636964656401056672616d650102746f01026f6b030500030102030109636f6e6669726d656410081301030282050402";
const LG_ROWS = `[...document.querySelectorAll("#lg-rows tr")].map(r=>({id:r.dataset.id,time:r.cells[0].textContent,topic:r.cells[1].textContent,what:r.cells[2].textContent}))`;
const LG_IDS = (list) => `[...document.querySelectorAll("#${list} li")].map(l=>l.dataset.id)`;
const LG_SET = (id, value) => `(()=>{const s=document.getElementById("${id}");s.value=${JSON.stringify(value)};s.dispatchEvent(new Event("change"))})()`;
const LG_OPTIONS = (id) => `[...document.getElementById("${id}").options].map(o=>o.value)`;
const LG_SHOWN = 'document.getElementById("lg-dlg")&&document.getElementById("lg-dlg").open&&document.querySelectorAll("#lg-rows tr").length>0';
const LG_BUTTON = (id, cls) => `document.querySelector('#lib .vw-scan[data-id="${id}"] .${cls}')`;
async function logOpened(id) {
  await openTheFolder(id);
  await ev(LG_BUTTON(id, "vw-log-open") + ".click()");
  await until(LG_SHOWN, "the log of " + id, 30000);
}
async function logClosed() {
  await ev('document.getElementById("lg-close").click()');
  return ev("!document.getElementById('lg-dlg').open");
}
async function scanlog(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  await libPut(R().lib, "lib");
  await ev('window.__pick="lib";libPick().then(()=>lib.state)');
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(6), "six scans", 60000);
  out.buttons = await ev(`(()=>{const f=document.getElementById("vw-log-file"),again=document.getElementById("vw-again");
    return {fileButton:f.textContent,besideAgain:f.nextElementSibling===again||f.previousElementSibling===again,notes:""}})()`);
  for (const n of [1, 2, 3, 4, 5, 6]) {
    const folder = "2026-12-25_00" + n;
    await openTheFolder(folder);
    out.buttons[folder] = await ev(`[...document.querySelectorAll("#lib .vw-log-open,#lib .vw-log-export")].map(b=>({text:b.textContent,disabled:b.disabled,title:b.getAttribute("title")}))`);
    out.buttons.notes += await ev(`[...document.querySelectorAll("#lib .vw-scan p")].map(p=>p.textContent).join(" ")`);
  }
  out.buttons.logFiles = await inPage(async () => {
    const files = {};
    for (const { name, handle } of (await libFoldersLastNameFirst()).folders) files[name] = (await folderLook(name, handle)).logFile;
    return files;
  });
  await logOpened("2026-12-25_001");
  const g = out.golden = { title: await ev('document.getElementById("lg-title").textContent'), rows: await ev(LG_ROWS) };
  g.localTime = await ev(`(()=>{const d=new Date(1798103137100),p=(n,w=2)=>String(n).padStart(w,"0");
    return d.getFullYear()+"-"+p(d.getMonth()+1)+"-"+p(d.getDate())+" "+p(d.getHours())+":"+p(d.getMinutes())+":"+p(d.getSeconds())+"."+p(d.getMilliseconds(),3)})()`);
  g.frames = await ev(LG_OPTIONS("lg-frame"));
  g.topics = await ev(LG_OPTIONS("lg-topic"));
  await ev(LG_SET("lg-frame", "2"));
  g.frame2 = (await ev(LG_ROWS)).length;
  await ev(LG_SET("lg-topic", "focus.chosen"));
  g.chosen = (await ev(LG_ROWS)).length;
  await ev(LG_SET("lg-frame", ""));
  await ev(LG_SET("lg-topic", ""));
  await ev('document.querySelector(\'#lg-rows tr[data-id="2.1"]\').click()');
  g.led = await ev(LG_IDS("lg-led"));
  g.followed = await ev(LG_IDS("lg-next"));
  await ev('document.querySelector(\'#lg-rows tr[data-id="1.1"]\').click()');
  g.firstLed = await ev(LG_IDS("lg-led"));
  g.firstFollowed = await ev(LG_IDS("lg-next"));
  await ev(LG_SET("lg-topic", "frame.decided"));
  await ev('document.querySelector(\'#lg-rows tr[data-id="2.1"]\').click()');
  await ev('document.querySelector("#lg-led li[data-id=\'1.1\']").click()');
  g.pickedAway = { text: await ev('document.getElementById("lg-pick").textContent'), rows: (await ev(LG_ROWS)).length, hidden: await ev('document.getElementById("lg-pick").hidden') };
  g.listTab = await ev('[...document.querySelectorAll("#lg-led li,#lg-next li")].every(l=>l.tabIndex===0)');
  await ev('document.querySelector("#lg-next li[data-id=\'1.2\']").dispatchEvent(new KeyboardEvent("keydown",{key:"Enter",bubbles:true}))');
  g.byKey = await ev('document.getElementById("lg-pick").textContent');
  await ev('document.querySelector("#lg-led li").dispatchEvent(new KeyboardEvent("keydown",{key:" ",bubbles:true}))');
  g.bySpace = await ev('document.getElementById("lg-pick").textContent');
  await ev(LG_SET("lg-topic", ""));
  g.closed = await logClosed();
  g.released = await until("lgView.entries.length===0&&document.querySelectorAll('#lg-rows tr').length===0", "the log let go", 10000);
  await ev(`(()=>{window.__saved=null;HTMLAnchorElement.prototype.click=function(){const a=this;
    fetch(a.href).then(r=>r.text()).then(text=>{window.__saved={name:a.download,text}})}})()`);
  await openTheFolder("2026-12-25_001");
  await ev(LG_BUTTON("2026-12-25_001", "vw-log-export") + ".click()");
  const e = out.exported = await until("window.__saved", "export saved", 20000);
  await ev("window.__saved=null");
  await openTheFolder("2026-12-25_003");
  await ev(LG_BUTTON("2026-12-25_003", "vw-log-export") + ".click()");
  const later = await until("window.__saved", "later export saved", 20000);
  e.laterName = later.name;
  e.laterText = later.text;
  const t0 = Date.now();
  await logOpened("2026-12-25_003");
  const x = out.stranger = { ran: await ev("window.__ran===undefined?null:window.__ran"), title: await ev('document.getElementById("lg-title").textContent'),
    images: await ev('document.querySelectorAll("#lg-dlg img").length'), rows: await ev(LG_ROWS), topics: await ev(LG_OPTIONS("lg-topic")) };
  await ev('document.querySelector(\'#lg-rows tr[data-id="1.1"]\').click()');
  x.led = await ev(LG_IDS("lg-led"));
  x.followed = await ev(LG_IDS("lg-next"));
  await ev('document.querySelector(\'#lg-rows tr[data-id="1.3"]\').click()');
  x.ledOfThird = await ev(LG_IDS("lg-led"));
  x.ranAfter = await ev("window.__ran===undefined?null:window.__ran");
  x.imagesAfter = await ev('document.querySelectorAll("#lg-dlg img,#lib img").length');
  x.listsText = await ev('document.getElementById("lg-pick").textContent+"|"+document.getElementById("lg-led").textContent+"|"+document.getElementById("lg-next").textContent');
  await ev(LG_SET("lg-frame", "1"));
  x.frame1 = (await ev(LG_ROWS)).length;
  await ev(LG_SET("lg-frame", "2"));
  x.frame2 = (await ev(LG_ROWS)).length;
  x.msSpent = Date.now() - t0;
  await logClosed();
  const t1 = Date.now();
  await logOpened("2026-12-25_004");
  const l = out.long = { first: (await ev(LG_ROWS)).length };
  await ev('document.getElementById("lg-more").click()');
  l.more = (await ev(LG_ROWS)).length;
  l.count = await ev('document.getElementById("lg-count").textContent');
  await ev('document.getElementById("lg-wrap").scrollTop=2000');
  l.scrolled = await ev('document.getElementById("lg-wrap").scrollTop>0');
  await ev(LG_SET("lg-topic", "scan.tick"));
  l.scrollAfter = await ev('document.getElementById("lg-wrap").scrollTop');
  await ev("logViewPick('1.49999')");
  l.ledCount = await ev('+document.getElementById("lg-led").dataset.total');
  l.ledShown = await ev('document.querySelectorAll("#lg-led li").length');
  l.ledLast = await ev(LG_IDS("lg-led") + ".pop()");
  l.msSpent = Date.now() - t1;
  await logClosed();
  const r = out.refused = {};
  await openTheFolder("2026-12-25_005");
  await ev(LG_BUTTON("2026-12-25_005", "vw-log-open") + ".click()");
  await until('document.getElementById("vw-say").textContent.includes("not a scan log")', "the refusal", 30000);
  r.say = await ev('document.getElementById("vw-say").textContent');
  r.err = await ev('document.getElementById("vw-say").classList.contains("err")');
  r.dialogOpen = await ev('!!document.getElementById("lg-dlg")&&document.getElementById("lg-dlg").open');
  await openTheGrid(6);
  await ev(`(()=>{const i=document.getElementById("vw-log-input");
    Object.defineProperty(i,"files",{value:[new File(["not a log at all"],"sent.log")],configurable:true});
    i.dispatchEvent(new Event("change"))})()`);
  await until('document.getElementById("vw-say").textContent.startsWith("sent.log")', "the refusal of the file", 30000);
  r.picked = await ev('document.getElementById("vw-say").textContent');
  await ev(`(()=>{const i=document.getElementById("vw-log-input");
    Object.defineProperty(i,"files",{value:[new File([new Uint8Array(${JSON.stringify([...Buffer.from(SCAN_LOG_GOLDEN_HEX, "hex")])})],"sent.log")],configurable:true});
    i.dispatchEvent(new Event("change"))})()`);
  await until(LG_SHOWN, "the log of a file", 30000);
  r.fileTitle = await ev('document.getElementById("lg-title").textContent');
  r.fileRows = (await ev(LG_ROWS)).length;
  await ev('document.querySelector(\'#lg-rows tr[data-id="1.2"]\').click()');
  await look1("scan-log-light", 1280, 800);
  await logClosed();
  const HTML_NAME = "<img src=x onerror=window.__ran=1>.log";
  const choose = (name, bytes) => ev(`(()=>{const i=document.getElementById("vw-log-input");
    Object.defineProperty(i,"files",{value:[new File([new Uint8Array(${JSON.stringify(bytes)})],${JSON.stringify(name)})],configurable:true});
    i.dispatchEvent(new Event("change"))})()`);
  await choose(HTML_NAME, [...Buffer.from("not a log at all")]);
  await until('document.getElementById("vw-say").textContent.startsWith("<img")', "html name refused", 30000);
  r.htmlRefused = { say: await ev('document.getElementById("vw-say").textContent'), ran: await ev("window.__ran===undefined?null:window.__ran"), images: await ev('document.querySelectorAll("#lib img").length') };
  await choose(HTML_NAME, [...Buffer.from(SCAN_LOG_GOLDEN_HEX, "hex")]);
  await until(LG_SHOWN, "html name accepted", 30000);
  r.htmlAccepted = { title: await ev('document.getElementById("lg-title").textContent'), ran: await ev("window.__ran===undefined?null:window.__ran"), images: await ev('document.querySelectorAll("#lg-dlg img,#lib img").length') };
  await logClosed();
  const golden = [...Buffer.from(SCAN_LOG_GOLDEN_HEX, "hex")],
    ends = out.ends = {};
  for (const [name, bytes] of [["whole", golden], ["cut", golden.slice(0, -3)], ["damaged", [...golden, 16, 0]]]) {
    await choose(name + ".log", bytes);
    await until(LG_SHOWN, "the log " + name, 30000);
    const seen = ends[name] = { count: await ev('document.getElementById("lg-count").textContent'), rows: (await ev(LG_ROWS)).length };
    await logClosed();
    await ev("window.__saved=null");
    await inPage((bytes) => logExport("any", new Uint8Array(bytes)), bytes);
    seen.exported = (await until("window.__saved", "the export of " + name, 20000)).text;
  }
  await openTheFolder("2026-12-25_006");
  await ev(LG_BUTTON("2026-12-25_006", "vw-log-open") + ".click()");
  await until(LG_SHOWN, "the long cell", 30000);
  const c = out.capped = { cell: await ev('document.querySelector("#lg-rows tr").cells[2].textContent.length'), end: await ev('document.querySelector("#lg-rows tr").cells[2].textContent.slice(-1)') };
  await ev('document.querySelector("#lg-rows tr").click()');
  c.full = await ev('document.getElementById("lg-pick").textContent.length');
  c.box = await ev('document.getElementById("lg-pick").getBoundingClientRect().height');
  c.window = await ev("innerHeight");
  c.boxTab = await ev('document.getElementById("lg-pick").tabIndex');
  c.listsShown = await ev(`(()=>{const d=document.getElementById("lg-dlg").getBoundingClientRect();
    return [...document.querySelectorAll(".lg-pair b")].every(b=>{const r=b.getBoundingClientRect();return r.height>0&&r.top>=d.top&&r.bottom<=d.bottom&&r.bottom<=innerHeight})})()`);
  await logClosed();
  await openTheFolder("2026-12-25_004");
  await ev(LG_BUTTON("2026-12-25_004", "vw-log-open") + ".click()");
  await openTheFolder("2026-12-25_001");
  await ev(LG_BUTTON("2026-12-25_001", "vw-log-open") + ".click()");
  await sleep(2500);
  const q = out.newest = { title: await ev('document.getElementById("lg-title").textContent'), rows: (await ev(LG_ROWS)).length };
  await logClosed();
  await openTheFolder("2026-12-25_004");
  await ev(LG_BUTTON("2026-12-25_004", "vw-log-open") + ".click()");
  await ev('location.hash=""');
  await sleep(2500);
  q.leftOpen = await ev('!!document.getElementById("lg-dlg")&&document.getElementById("lg-dlg").open');
  await openTheFolder("2026-12-25_001");
  await ev('__kit.rm("lib/scans/2026-12-25_001/scan.log")');
  await ev(LG_BUTTON("2026-12-25_001", "vw-log-open") + ".click()");
  await until('document.getElementById("vw-say").classList.contains("err")', "the removed log", 30000);
  const m = out.removed = { say: await ev('document.getElementById("vw-say").textContent'), open: await ev('!!document.getElementById("lg-dlg")&&document.getElementById("lg-dlg").open') };
  await openTheFolder("2026-12-25_003");
  await ev(LG_BUTTON("2026-12-25_003", "vw-log-open") + ".click()");
  await until(LG_SHOWN, "a log after the error", 30000);
  m.errAfter = await ev('document.getElementById("vw-say").classList.contains("err")');
  m.sayAfter = await ev('document.getElementById("vw-say").textContent');
  await logClosed();
  await inPage((bytes) => __kit.put("lib/scans/2026-12-25_001/scan.log", new Uint8Array(bytes)), golden);
  await openTheFolder("2026-12-25_001");
  await ev('__kit.rm("lib/scans/2026-12-25_001/scan.log")');
  m.redrawn = await inPage(async () => {
    const real = folderLook, say = document.getElementById("vw-say"),
      openLog = document.querySelector('#lib .vw-scan[data-id="2026-12-25_001"] .vw-log-open'),
      saidNow = () => [say.textContent, say.classList.contains("err")];
    let goOn;
    const held = new Promise((resolve) => (goOn = resolve));
    folderLook = async (...of) => {
      await held;
      return real(...of);
    };
    try {
      const redraw = vwShow();
      openLog.click();
      while (!say.classList.contains("err")) await new Promise((later) => setTimeout(later, 20));
      goOn();
      await redraw;
      const afterIt = saidNow();
      await vwShow();
      return { afterIt, afterTheNext: saidNow() };
    } finally {
      folderLook = real;
    }
  });
  const f = out.flushed = {};
  for (const mode of ["works", "fails"]) {
    await inPage(async (mode) => {
      const { id } = await libLatest("2026-12-25_003");
      await scanLogStart(id, false);
      if (mode === "fails") FileSystemFileHandle.prototype.createWritable = async () => { throw new DOMException("no writing", "NotAllowedError"); };
      scanLog(id, "x.waiting", { mode });
    }, mode);
    await logOpened("2026-12-25_003");
    f[mode] = (await ev(LG_ROWS)).filter((row) => row.topic === "x.waiting").length;
    await logClosed();
  }
  await cdp("Emulation.clearDeviceMetricsOverride", {}, R().sid);
}

const SCAN_FOLDERS_NOW = "lib.dir.getDirectoryHandle('scans').then(libList).then(m=>[...m.keys()].sort(),()=>[])";
async function scanlogstart(out) {
  await landAndPick(out);
  await scanLogTab([]);
  const said = 'document.getElementById("st").textContent',
    pressScanAndBeRefused = async () => {
      await ev('st("")');
      await click("scan");
      await until("!startingScan&&" + said, "the scan refused", 30000);
      await ev("scanLogFlushAll()");
      return { said: await ev(said), folders: await ev(SCAN_FOLDERS_NOW) };
    };
  const b = await newTabWithOwnSession();
  await cdp("Page.navigate", { url: R().url }, b);
  await until("typeof claim==='function'&&typeof scanLog==='function'", "another device", 30000, b);
  await ev("claim(1)", b);
  await until("!ctl()", "the other device controls", 20000);
  out.watching = await pressScanAndBeRefused();
  await ev("claim(1).then(()=>watchQ())");
  await cdp("Page.navigate", { url: "about:blank" }, b);
  await until(SCAN_CLICK_IS_OVER, "scan offered again", 20000);
  await ev(REFUSE_POSTS);
  out.refused = await pressScanAndBeRefused();
  await ev('__posts="pass"');
  await until(SCAN_CLICK_IS_OVER, "scan offered after the refusal", 20000);
  out.film = await ev('document.getElementById("em").value');
  await click("scan");
  await until('typeof liveBar==="object"&&liveBar.line>0&&frames.length>=1&&openScanId===cur', "live rows", 60000);
  out.isPreviewRunning = await ev("!!pvOpen()");
  const folder = (out.folder = await ev("location.hash.slice(3)"));
  await ev("scanLogSettings.get(cur).written");
  await ev("scanLogFlush(cur)");
  out.started = await inPage((f) => __log.lines(f), folder);
  out.version = await ev('ft("version")');
  out.map = await ev('get("/api/focusmap")');
  releaseGatedStream();
  await previewEnd();
  await quiet();
  await ev("scanLogFlush(cur)");
  out.previewed = { lines: await inPage((f) => __log.lines(f), folder), frames: await ev("frames") };

  out.shownBefore = await rst();
  await inPage(() => {
    const real = window.fetch;
    window.fetch = (path, options) => String(path).startsWith("/api/ledger")
      ? Promise.resolve(new Response('{"error":"no ledger"}', { status: 500, statusText: "Broken" }))
      : String(path).startsWith("/api/gone") ? Promise.reject(new TypeError("Failed to fetch")) : real(path, options);
    setTimeout(() => { throw new Error("boom"); });
    setTimeout(() => { Promise.reject(new Error("lost")); });
  });
  await ev("ledgerOf(cur)");
  await ev('api("/api/gone?token=secret",{method:"PUT"}).catch(()=>0)');
  await ev('W.onerror({message:"worker broke",filename:"ftweb.js",lineno:3,colno:4})');
  await sleep(300);
  out.shownAfter = await rst();
  await ev("scanLogFlush(cur)");
  out.errors = await inPage((f) => __log.lines(f), folder);

  await inPage(async () => {
    const until = performance.now() + 2500;
    while (performance.now() < until) {
      for (let n = 0; n < 50; n++) setTimeout(() => { throw new Error("again and again"); });
      await new Promise((resolve) => setTimeout(resolve, 50));
    }
    const post = W.postMessage;
    W.postMessage = function (message, transfer) {
      if (message.op === "version") setTimeout(() => post.call(W, message, transfer), 700);
      else post.call(W, message, transfer);
    };
    await Promise.all([ft("version"), ft("version")]);
    W.postMessage = post;
    await new Promise((resolve) => setTimeout(resolve, 1300));
    st("said on the page");
    st("");
    st("frame 1 · 45 %");
    fmSay("focus said");
    wrSay(1, "frame 1: saving 3 %");
    wrSay(1, "writer said");
    logSay("test", "one\ntwo");
    st(textForUser(engineRefusal("someOp", "raw reason"), "plain sentence"), 1);
    engineRefusal("logIndex", "the log's own question");
    lastWordByFrame.clear();
    st("");
  });
  await ev("scanLogFlush(cur)");
  out.repeated = await inPage((f) => __log.lines(f), folder);

  const settings = () => inPage(async (f) => {
    await scanLogSettingChanged(cur);
    await scanLogFlush(cur);
    return (await __log.lines(f)).filter((l) => l.topic === "start.scan");
  }, folder);
  out.settingsSame = await settings();
  out.otherFilm = await ev('[...document.getElementById("pfilm").options].map(o=>o.value).find(v=>v!==openScan.emulsion)');
  await ev('setFilm("printEmulsion",' + JSON.stringify(out.otherFilm) + ")");
  await quiet();
  out.settingsChanged = await settings();

  await until(ADD_ENABLED, "add scan offered", 30000);
  await keepAScanOfPreview1(folder);
  await ev('__posts="refuse";st("")');
  await click("add");
  await until('!startingScan&&document.getElementById("rst").textContent', "add scan refused", 30000);
  await quiet();
  await ev("scanLogFlushAll()");
  out.addRefused = { lines: await inPage((f) => __log.lines(f), folder), names: await inPage((f) => __log.names(f), folder) };
  const removalFails = () => ev('window.__remove=libRemoveNewRecord;libRemoveNewRecord=async()=>{throw new DOMException("the disk says no","NoModificationAllowedError")};0'),
    removalWorks = () => ev("libRemoveNewRecord=__remove;0");
  await removalFails();
  await until(ADD_ENABLED, "add scan offered again", 30000);
  await ev('st("")');
  await click("add");
  await until('!startingScan&&document.getElementById("rst").textContent', "add scan refused, its record left", 30000);
  await removalWorks();
  await quiet();
  await ev("scanLogFlushAll()");
  out.addLeft = await inPage((f) => __log.lines(f), folder);
  await ev("lib.dir.getDirectoryHandle('scans').then(d=>d.getDirectoryHandle(" + JSON.stringify(folder) + ")).then(d=>d.removeEntry('preview2.json'))");

  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  await scanLogTab([]);
  await quiet();
  await ev("scanLogFlushAll()");
  out.reopened = await inPage((f) => __log.lines(f), folder);

  await pick(2);
  await dragSelectedRightEdgeLeft(40);
  await quiet();
  const dragged = await ev("frame(2)"),
    endedPreview = await ev('[...stripTasksById.values()].find((j) => j.kind === "preview").id');
  await until(AGAIN_OFFERED, "Retry preview offered", 30000);
  await click("again");
  await until('[...stripTasksById.values()].some((j) => j.kind === "preview" && j.id !== ' + endedPreview + ")", "previewed again", 30000);
  await previewEnd();
  await quiet();
  await ev("scanLogFlushAll()");
  out.previewedAgain = { dragged, kept: await ev("frame(2)"), lines: await inPage((f) => __log.lines(f), folder) };
  await inPage(() => {
    const real = window.fetch,
      given = (window.__given = []),
      write = scanLog;
    window.__answers = {};
    window.fetch = (path, options) => {
      const answer = __answers[((options && options.method) || "GET") + " " + path];
      return answer ? answer() : real(path, options);
    };
    window.__broken = (error) => async () => new Response(JSON.stringify({ error }), { status: 500, statusText: "Broken" });
    scanLog = (scanId, topic, fields, causes) => {
      given.push({ scanId, topic, ...fields });
      return write(scanId, topic, fields, causes);
    };
    window.__givenWhile = async (run) => {
      const before = __given.length;
      await run();
      return __given.slice(before);
    };
  });
  out.overlapping = await inPage(() => __givenWhile(async () => {
    const real = ft.t,
      answers = [{ err: "bad row A" }, { err: "disk B" }, { left: 1, bytes: [1] }],
      writable = { write: async () => { throw new DOMException("no room left", "QuotaExceededError"); }, abort: async () => {} },
      dir = { getFileHandle: async () => ({ createWritable: async () => writable }), removeEntry: async () => {} },
      sinks = [null, null, await fileSink(dir, "x.dng")];
    ft.t = (op, ...rest) => (op === "feed" ? Promise.resolve({ dng: [answers.shift()], jpeg: [] }) : real(op, ...rest));
    await Promise.all(sinks.map((sink, k) =>
      wrFeed({ s: "elsewhere", id: 0, halt: 1, n: 1, td: { state: "done" },
               fs: [{ n: k + 1, dng: { h: 90 + k, sink }, jpg: null, heightRows: 0 }] }, new Uint8Array(1))));
    ft.t = real;
    lastWordByFrame.clear();
    [1, 2, 3].forEach((n) => framesToRetry.delete(n));
  }));
  out.stalePairing = await inPage(() => __givenWhile(async () => {
    textForUser(engineRefusal("someOp", "stale"), "it could not run");
    st("it could not run on this frame", 1);
    await new Promise((resolve) => setTimeout(resolve));
    st("it could not run", 1);
    st(textForUser(engineRefusal("someOp", "said once"), "a plain sentence"), 1);
    st("");
  }));
  out.fetchedDirectly = await inPage(() => __givenWhile(async () => {
    __answers["GET /api/focusmap"] = __broken("no map");
    __answers["DELETE /api/tasks/77"] = __broken("held");
    await get("/api/focusmap");
    lastDecisionAsked[1] = "pending";
    await unconfirm({ n: 1 }, { id: 77, closed: 0, frames: [1] }, "pending", actionTaken("frame.decided", { frame: 1, to: "pending" }));
    __answers["GET /api/focusmap"] = () => Promise.reject(new TypeError("Failed to fetch"));
    await get("/api/focusmap").catch(() => 0);
    st("");
  }));

  out.hanging = await inPage(async () => {
    __answers = { "GET /api/focusmap": () => new Promise(() => {}), "GET /api/status": __broken("no status") };
    const within = (work) => Promise.race([work.then(() => true), new Promise((resolve) => setTimeout(resolve, 9000, false))]),
      started = scanLogStartBlock(cur, openScan),
      atOnce = { ...scanLogLatest(cur, "start.scan").fields },
      isStarted = await within(started),
      later = { ...scanLogLatest(cur, "start.scan").fields },
      page = { ...scanLogLatest(cur, "start.page").fields },
      paper = openScan.paper;
    openScan.paper = "another paper";
    const isChangeSaid = await within(scanLogSettingChanged(cur)),
      changed = { ...scanLogLatest(cur, "start.scan").fields };
    openScan.paper = paper;
    return { atOnce, isStarted, later, page, isChangeSaid, changed };
  });
  await ev("scanLogFlush(cur)");
  out.beforeLate = (await inPage((f) => __log.lines(f), folder)).length;
  await inPage(async () => {
    let answer;
    __answers = { "GET /api/focusmap": () => new Promise((resolve) => (answer = resolve)) };
    const started = scanLogStartBlock(cur, openScan);
    await scanLogFlush(cur);
    answer(new Response("a late map"));
    await started;
    await scanLogFlush(cur);
    __answers = {};
  });
  out.late = (await inPage((f) => __log.lines(f), folder)).slice(out.beforeLate);

  await quiet();
  const older = (out.older = await ev("cur"));
  out.review = await inPage(() => __givenWhile(() => st("in the review")));
  await ev('location.hash=""');
  await until(LANDING_SHOWN + "&&" + SCAN_CLICK_IS_OVER, "the home screen", 30000);
  await quiet();
  out.home = await inPage(() => __givenWhile(() => {
    st("at home");
    engineRefusal("someOp", "at home too");
    reviewLog("x.action", {});
  }));
  out.homeAtWork = await inPage(() => __givenWhile(async () => {
    let end;
    const work = untilDone(new Promise((resolve) => (end = resolve)), SAVING);
    engineRefusal("someOp", "saving at home");
    ed = { id: "edited" };
    engineRefusal("someOp", "saving beside the editor");
    st("frames 1, 2 \u00b7 calibrating");
    edSay("the editor's own words");
    await api("/api/none").catch(() => 0);
    await ft("lookRows", 0, new Uint8Array(1)).catch(() => 0);
    await engineCallIsAbout("developed", ft("window", "no such question", "{}")).catch(() => 0);
    await ft("window", "no such question", "{}").catch(() => 0);
    end();
    await work;
    await 0;
    engineRefusal("someOp", "only the editor");
    ed = { get id() { throw new Error("not there"); } };
    st("no id could be found");
    ed = null;
    idBeingStarted = "starting";
    startingScan = true;
    st("on its way");
    startingScan = false;
    st("its review never opened");
    const home = location.href;
    history.replaceState(null, "", "#s=starting");
    st("its review opens");
    history.replaceState(null, "", home);
    idBeingStarted = "";
    st("");
  }));
  await ev(REFUSE_POSTS);
  await inPage(() => {
    const select = document.getElementById("holder");
    select.value = "24x217";
    select.dispatchEvent(new Event("change", { bubbles: true }));
    __given.length = 0;
  });
  out.refusedBesideOlder = { ...(await pressScanAndBeRefused()), given: await ev("__given") };
  await removalFails();
  const { folders } = await pressScanAndBeRefused(),
    leftFolder = folders.find((name) => name !== folder);
  await removalWorks();
  out.newLeft = await inPage((f) => __log.lines(f), leftFolder);
  await ev("lib.dir.getDirectoryHandle('scans').then(d=>d.removeEntry(" + JSON.stringify(leftFolder) + ",{recursive:true}))");
  await ev('__posts="pass"');

  out.next = "2025-01-02_001.preview1";
  await ev("scanNew(525,'24x217','',true).then((scan)=>scanWrite(" + JSON.stringify(out.next) + ",scan,true,lib.dir))");
  await ev("location.hash=" + JSON.stringify("#s=" + folder));
  await until(LOADED_WITH_A_FRAME_PICKED, "the older scan open again", 90000);
  await quiet();
  await inPage(async (next) => {
    let stepAsked;
    const engine = ft.t,
      write = scanWrite,
      isStepAsked = new Promise((resolve) => (stepAsked = resolve)),
      isNextShown = async () => {
        while (cur !== next) await new Promise((resolve) => setTimeout(resolve, 5));
      };
    ft.t = async (op, ...rest) => {
      if (op !== "scanChange" || cur === next) return engine(op, ...rest);
      stepAsked();
      await isNextShown();
      throw engineRefusal(op, "the step was refused");
    };
    scanWrite = async () => {
      await isNextShown();
      ft.t = engine;
      scanWrite = write;
      window.__openWhileSaving = openScanId;
      await api("/api/none").catch(() => 0);
      throw new Error("the write was refused");
    };
    __given.length = 0;
    scanSave();
    await isStepAsked;
    location.hash = "#s=2025-01-02_001";
  }, out.next);
  await until("openScanId===" + JSON.stringify(out.next), "the next scan open", 30000);
  await quiet();
  out.leaving = { open: await ev("__openWhileSaving"), given: await ev("__given") };
  out.scannerLines = await inPage(() => __givenWhile(async () => {
    const opened = cur;
    cur = "being.added";
    st("while Add scan opens it");
    cur = opened;
    onLine("of no task", 0);
  }));
  out.held = await inPage(async (older, folder) => {
    const heldTask = lastQ.tasks[0],
      { boot } = lastQ,
      pause = () => new Promise((resolve) => setTimeout(resolve, 60)),
      list = (tasks) => qApply({ ...lastQ, tasks: Object.entries(tasks).map(([id, strip]) => ({ ...heldTask, id: Number(id), strip, state: "done" })) },
        [["seen", [...boxActiveTaskIds]]]),
      send = (kind, data) => eventStream.dispatchEvent(new MessageEvent(kind, { data: JSON.stringify(data) })),
      logged = (scanId) => {
        const lines = scanLogsNotStarted.get(scanId);
        return lines ? { dropped: lines.dropped, lines: lines.waiting.filter(({ topic }) => topic === "scanner.line").map(({ t, fields }) => ({ t, ...fields })) } : null;
      },
      seen = {};
    list({ 4321: "running.preview1" });
    onLine("of its own task", 4321);
    seen.arrivedAfter = Date.now();
    onLine("held first", 4322);
    onLine("held second", 4322);
    onLine("held 5 %", 4322);
    seen.arrivedBefore = Date.now();
    await pause();
    seen.beforeAnyQueue = logged("late.preview1");
    list({ 4321: "running.preview1" });
    seen.afterAQueueWithoutIt = logged("late.preview1");
    list({ 4321: "running.preview1", 4322: "late.preview1" });
    onLine("after it is listed", 4322);
    list({ 4321: "running.preview1", 4322: "late.preview1" });
    seen.listed = logged("late.preview1");

    onLine("another task's settings", 4326);
    for (let n = 0; n < 1005; n++) onLine("line " + n, 4324);
    list({ 4321: "running.preview1", 4324: "flooded.preview1", 4326: "first.preview1" });
    seen.flooded = logged("flooded.preview1");
    seen.beforeTheFlood = logged("first.preview1");

    const reopen = () => eventStream.dispatchEvent(new Event("open")),
      reopenedLines = async () => {
        await pause();
        await pause();
        await scanLogFlush(older);
        return (await __log.lines(folder)).filter((line) => line.topic === "scanner.line" && line.task === 4327).map((line) => line.text);
      };
    list({ 4321: "running.preview1", 4327: older });
    reopen();
    send("line", { id: 4327, text: "after one drop" });
    seen.afterOneDrop = await reopenedLines();
    reopen();
    send("line", { id: 4327, text: "between two drops" });
    reopen();
    send("line", { id: 4327, text: "after two drops" });
    seen.afterTwoDrops = await reopenedLines();
    __answers = { "GET /api/tasks": __broken("no list") };
    reopen();
    send("line", { id: 4327, text: "while the list is refused" });
    seen.whileRefused = await reopenedLines();
    __answers = {};
    send("queue", lastQ);
    seen.afterTheNextQueue = await reopenedLines();

    onLine("of the earlier boot", 4323);
    reopen();
    send("line", { id: 4321, text: "of a boot never said" });
    eventStream.dispatchEvent(new Event("open"));
    send("line", { id: 4321, text: "of the later boot" });
    send("line", { id: 4323, text: "of the later boot" });
    const later = (tasks, rev) => ({ ...lastQ, boot: boot + 1, rev, tasks });
    send("queue", later([], 1));
    send("queue", later([4321, 4323].map((id) => ({ ...heldTask, id, strip: "later" + id + ".preview1", state: "done" })), 2));
    while (lastQ.boot !== boot + 1 || !lastQ.tasks.length) await pause();
    seen.running = logged("running.preview1");
    seen.later = ["later4321.preview1", "later4323.preview1"].map(logged);

    eventStream.close();
    watchQ = () => {};
    onLine("held as control goes", 4325);
    const listOfTheLaterBoot = () => {
      lastQ = { ...lastQ, boot: boot + 1 };
      list({ 4325: "taken.preview1" });
    };
    onSession({ epoch: epoch + 1 });
    onLine("only watched", 4325);
    listOfTheLaterBoot();
    seen.whileWatching = logged("taken.preview1");
    await claim(1);
    listOfTheLaterBoot();
    seen.takenBack = logged("taken.preview1");
    return seen;
  }, older, folder);
}

const LOG_OF = async (id = cur) => {
  await scanLogFlushAll();
  return __log.lines((await libPlace(id)).folder);
};
const scanLogNow = () => inPage(LOG_OF);
async function linesOfTheScanLog(folder) {
  await ev("typeof __kit==='object'||(" + KIT + ",0)");
  await ev("typeof __log==='object'||(" + SCAN_LOG_KIT + ",0)");
  return inPage(LOG_OF, folder + ".preview1");
}
const theLogAndWhatItMustExplain = () => inPage(async () => {
  await api("/api/not-there/" + sessionToken).catch(() => 0);
  await scanFlush();
  await scanLogFlushAll();
  const { folder } = await libPlace(cur),
    dir = await libFolder(folder),
    log = await logViewBytesOf(dir, "scan.log"),
    click = HTMLAnchorElement.prototype.click;
  let saved;
  HTMLAnchorElement.prototype.click = function () {
    saved = fetch(this.href).then((r) => r.text());
  };
  try {
    await logExport(folder, log);
  } finally {
    HTMLAnchorElement.prototype.click = click;
  }
  return { exported: await saved, file: new TextDecoder("latin1").decode(log), queue: await api("/api/tasks"),
           record: JSON.parse(await (await (await libFileAt(dir, "preview1.json")).getFile()).text()) };
});
async function scanlogagain(out) {
  await scanLogTab([]);
  await previewEnd();
  await pick(2);
  await dragSelectedRightEdgeLeft(40);
  await quiet();
  const kept = await ev("frameBoxes()");
  await pressAgainUntilPreviewed();
  await previewEnd();
  await quiet();
  out.again = { kept, lines: await scanLogNow() };
  out.whole = await theLogAndWhatItMustExplain();
  out.fullStrip = await inPage(async () => {
    const real = ft.t, numbers = Array.from({ length: 64 }, (_, i) => i + 1),
      box = (n) => ({ n, x: n + 0.123, y: 2.5, w: 30.25, h: 40.75 });
    frames = numbers.map((n) => ({ ...box(n), x: n }));
    jobBeforePreviewAgain = "a job";
    ft.t = async (op, ...a) => op === "framesRedetect" ? { n: numbers, shift: [0.1, 0.2], text: "x".repeat(20000) }
      : op === "jobJson" ? { frames: numbers.map(box) } : real(op, ...a);
    const followed = { id: cur }, streamedBefore = streamedPreview;
    streamedPreview = followed;
    const latest = () => scanLogLatest(cur, "frames.matched"),
      again = async () => {
        streamedPreview = followed;
        jobBeforePreviewAgain = "a job";
        await redetectNow(followed);
        return latest();
      };
    try {
      framesDetectedSay({ frames, grid: true }, followed);
      const { fields, causes } = await again(),
        whole = { fields: JSON.parse(JSON.stringify(fields)), causes: causes.length };
      followed.boxLines = new Map();
      startingScan = true;
      $("again").onclick();
      startingScan = false;
      const refusedPress = scanLogLatest(cur, "preview.again");
      whole.isThePressRefused = refusedPress.fields.changed === false;
      const after = await again();
      whole.namesAPressThatDidNothing = after.causes.includes(refusedPress);
      const answer = ft.t;
      ft.t = (op, ...rest) => {
        if (op === "jobJson") streamedPreview = { id: "another" };
        return answer(op, ...rest);
      };
      whole.isLoggedAfterMovingOn = (await again()) !== after;
      return whole;
    } finally {
      streamedPreview = streamedBefore;
      ft.t = real;
    }
  });
}
async function scanlogscan(out) {
  await scanLogTab([]);
  await previewEnd();
  const dragOf = async (n) => {
    await pick(n);
    const jobBefore = (await scanNow()).job;
    await dragSelectedRightEdgeLeft(40);
    await until(scanHas("s.job!==" + JSON.stringify(jobBefore)), "crop kept");
    await quiet();
  };
  await dragOf(4);
  await ctrlKey("z");
  await until("undo.re.length===1", "the crop undone");
  await dragOf(5);
  await dragOf(5);
  await dragOf(2);
  out.planned = { lines: await scanLogNow(),
                  estimates: await ev('Promise.all(frames.map(async(f)=>[f.n,(await ft("frameEstimate",openScan.job,f.n)).seconds])).then(Object.fromEntries)') };
  await ev("countdownMs=300");
  for (const n of [1, 2]) {
    await pick(n);
    await key("Enter");
  }
  await until('[1,2].every((n)=>framesWithDngInLibrary.includes(n))&&[...stripTasksById.values()].every((j)=>j.closed)', "frames 1 and 2 scanned", 180000);
  await ev(WR_IDLE);
  await quiet();
  out.scanned = { lines: await scanLogNow(), pageLog: await ev("logLines.slice()"), scan: await scanNow() };
  await ev("rescan.add(1);maybeStart()");
  await until("!rescan.has(1)&&[...stripTasksById.values()].every((j)=>j.closed)", "frame 1 scanned again", 120000);
  await ev(WR_IDLE);
  await quiet();
  out.rescanned = await scanLogNow();
  out.whole = await theLogAndWhatItMustExplain();

  out.notStarted = await inPage(async () => {
    const whys = () => [...scanNotStartedLastWhy.entries()].filter(([id]) => id === cur).map(([, why]) => why);
    await maybeStart();
    const first = whys(), before = scanLogLatest(cur, "scan.not_started");
    await maybeStart();
    return { first, isSaidOnce: scanLogLatest(cur, "scan.not_started") === before };
  });
  await inPage(async () => {
    const countdownBefore = countdownMs, fitsBefore = sayUnlessItFitsTheFolder,
      press = async (n, decision) => {
        await pick(n);
        await decide(decision);
        await queueChangesInTurn;
      };
    countdownMs = 1e9;
    for (const n of [3, 4, 5, 6]) await press(n, "confirmed");
    sayUnlessItFitsTheFolder = () => false;
    await press(3, "confirmed");
    sayUnlessItFitsTheFolder = fitsBefore;
    await press(5, "confirmed");
    dec[6] = "pending";
    const plan = await planFor([1, 2, 3, 4, 5, 6]),
      { peak } = scanLogLatest(cur, "focus.chosen", 1).fields,
      task = { name: "test", frames: [3, 4], body: {}, state: "queued" },
      startedAt = (offset) => ({ offset_from: { frame: 1, offset } }),
      queued = (id, record) => scanQueuedSay(cur, { ...task, ...record, id }, { ...plan, focusLines: focusLinesTheTaskStartsFrom(cur, record) });
    await press(4, "skipped");
    queued(9001, startedAt(Math.round(peak)));
    queued(9002, {});
    queued(9003, startedAt(Math.round(peak) + 15));
    for (const n of [3, 4, 5]) await press(n, "pending");
    endCountdown();
    countdownMs = countdownBefore;
    const list = (...ids) => qApply({ ...lastQ, tasks: [...lastQ.tasks.filter((t) => t.id < 9000),
      ...ids.map((id) => ({ id, kind: "scan", name: "test", strip: cur, frames: [3, 4], state: "done" }))] }, [["seen", [...boxActiveTaskIds]]]);
    list(9001);
    for (let k = 0; k <= 4000; k++) onLine("progress lines " + k + "/4000", 9001);
    for (let k = 0; k < 50; k++) onLine("the same words", 9001);
    onLine("progress focus 3 frame 2 at +500", 9001);
    onLine("no task's words", 0);
    onLine("words before their task", 9999);
    for (let k = 0; k <= 10; k++) onLine("progress lines " + k + "/20", 9999);
    window.__saidBefore = Date.now();
    onLine("last words", 9001);
    await new Promise((resolve) => clockAfter(1300, resolve));
    await scanLogFlushAll();
    window.__listLater = () => list(9001, 9999);
  });
  out.fed = await scanLogNow();
  await ev("__listLater()");
  out.listedLater = { saidBefore: await ev("__saidBefore"), lines: await scanLogNow() };
  out.otherScan = await inPage(async () => {
    const task = (id, state, reason) => ({ id, kind: "scan", name: "other", strip: "other", frames: [7], state, reason }),
      heard = async (...tasks) => onQueue({ ...lastQ, rev: lastQ.rev, tasks: [...lastQ.tasks.filter((t) => t.id < 9000), ...tasks] });
    await heard(task(9100, "running"));
    onLine("progress lines 5/10", 9100);
    onLine("words of the other scan", 9100);
    await heard(task(9100, "running"));
    await heard(task(9100, "failed", "the lamp is cold"));
    return scanLogsNotStarted.get("other").waiting.map((e) => ({ topic: e.topic, ...e.fields, hasCause: e.causes.length > 0 }));
  });
  out.goneAtOnce = await inPage(async () => {
    const real = window.fetch,
      answers = { "/api/tasks/9005": [200, { ok: true, was: "dropped" }], "/api/tasks/9006": [200, { ok: true, was: "stopping" }],
                  "/api/tasks/9007": [404, { error: "no such task" }], "/api/tasks/9010": [200, { ok: true, was: "dropped" }],
                  "/api/tasks/9011": [200, { ok: true, was: "dropped" }], "/api/tasks/9013": [404, { error: "no such task" }] },
      apply = (...states) => qApply({ ...lastQ, tasks: [...lastQ.tasks.filter((t) => t.id < 9000),
        ...states.map(([id, state]) => ({ id, kind: "scan", name: "removed" + id, strip: cur, frames: [1], state }))] }, [["seen", [...boxActiveTaskIds]]]),
      queued = (id) => {
        const task = { id, kind: "scan", name: "removed" + id, frames: [1], body: {}, state: "queued" };
        scanQueuedSay(cur, task, { plannedLine: null, decisionLines: [], focusLines: [] });
        return task;
      },
      decisionAgain = () => actionTaken("frame.decided", { ...decisionNow(1), to: dec[1] }),
      isDelete = (options) => options && options.method === "DELETE",
      answered = (status, body) => new Response(JSON.stringify(body), { status });
    window.fetch = async (path, options) => {
      if (isDelete(options) && answers[path]) return answered(...answers[path]);
      if (isDelete(options) && path === "/api/tasks?state=queued") return answered(200, { dropped: 1 });
      if (path === "/api/tasks") return answered(500, { error: "the list fails" });
      return real(path, options);
    };
    try {
      for (const id of [9005, 9006, 9007]) {
        lastDecisionAsked[1] = dec[1];
        await unconfirm({ n: 1 }, queued(id), dec[1], decisionAgain());
      }
      const stateNow = (id) => taskStateLine(lastQ.boot, id).fields.to ?? "queued",
        atOnce = { unlisted: stateNow(9007) };
      const ended = queued(9010), ranUnheard = queued(9011), stillListed = queued(9013);
      apply([9005, "queued"], [9006, "running"], [9010, "done"], [9011, "running"], [9013, "queued"]);
      for (const task of [ended, ranUnheard, stillListed]) await unconfirm({ n: 1 }, task, dec[1], decisionAgain());
      for (const id of [9008, 9009]) stripTasksById.set(id, queued(id));
      await clearQ();
      await new Promise((resolve) => clockAfter(200, resolve));
      atOnce.stillListed = stateNow(9013);
      apply([9006, "running"], [9008, "running"]);
      return atOnce;
    } finally {
      window.fetch = real;
    }
  });
  out.removed = await scanLogNow();

  out.stopWithoutATask = await inPage(async () => {
    const running = task, before = scanLogLatest(cur, "scan.stop"), said = document.getElementById("rst").textContent;
    task = null;
    await document.getElementById("stop").onclick();
    task = running;
    return { isLogged: scanLogLatest(cur, "scan.stop") !== before, isSaid: document.getElementById("rst").textContent !== said };
  });

  out.loggingThrows = await inPage(async () => {
    const write = scanLog, before = lastQ, plan = { plannedLine: null, decisionLines: [], focusLines: [] },
      posted = { id: 9501, name: "thrown", frames: [1], body: { focus: { sweep: [0] } } },
      heard = (state) => ({ ...before, rev: before.rev + 1, tasks: [...before.tasks, { id: 9500, kind: "scan", name: "thrown", strip: cur, frames: [1], state }] }),
      thrown = [];
    scanLog = () => {
      throw new Error("logging fails");
    };
    try {
      await onQueue(heard("running"));
      const isHeard = lastQ.tasks.some((t) => t.id === 9500);
      for (const [name, say] of Object.entries({
        heard: () => queueHeard({ boot: lastQ.boot, tasks: [null] }),
        seen: () => qApply(heard("done"), [["seen", [...boxActiveTaskIds]]]),
        gone: () => (scanLogTaskOf(lastQ.boot, 9500).state = "running", taskGoneSay(lastQ.boot, { id: 9500, kind: "scan" }, "dropped")),
        queued: () => focusStartSay(cur, posted, scanQueuedSay(cur, posted, plan)),
        planned: () => scanPlannedSay(cur, [1], linesOfTheDecisionsInUse(cur, [1]), { windows: 1, text: "" }),
      }))
        try {
          say();
        } catch (e) {
          thrown.push(name + ": " + e.message);
        }
      return { isHeard, thrown };
    } finally {
      scanLog = write;
      lastQ = before;
      stripTasksById.delete(9500);
    }
  });

  out.starts = await inPage(async () => {
    const realSync = qSync, realTable = queueTable, reviewed = cur, realCountdownMs = countdownMs, moments = {},
      pause = (ms) => new Promise((resolve) => clockAfter(ms, resolve)),
      whysIn = (scanId) => {
        const lines = scanLogLinesOf(scanId);
        return lines.waiting.filter(({ topic }) => topic === "scan.not_started").map(({ fields }) => fields.why);
      },
      say = async (name, run) => {
        await pause(1200);
        await scanLogFlushAll();
        await run();
        moments[name] = { here: whysIn(reviewed), messages: scanLogLinesOf(reviewed).waiting.filter((e) => e.topic === "message").map((e) => e.fields.text) };
      };
    let refuse;
    const heldSync = () => new Promise((resolve, reject) => (refuse = () => reject(new Error("the table fails")))),
      ready = () => {
        qSync = realSync;
        queueTable = { ...realTable, todo: [1], key: qFacts() };
      },
      stale = () => {
        qSync = heldSync;
        queueTable.key = "stale";
      };
    countdownMs = 50;
    try {
      await say("leftWhileAsking", async () => {
        stale();
        const starting = maybeStart();
        cur = "moved.on";
        refuse();
        await starting;
        moments.elsewhere = whysIn("moved.on");
        cur = reviewed;
      });
      await say("cancelled", async () => {
        ready();
        await maybeStart();
        stale();
        await pause(200);
        endCountdown();
        refuse();
        await pause(50);
      });
      await say("failed", async () => {
        ready();
        await maybeStart();
        stale();
        await pause(200);
        refuse();
        await pause(50);
      });
      const failNow = async () => {
        stale();
        const starting = maybeStart();
        refuse();
        await starting;
      };
      await say("failedAgain", failNow);
      await say("failedTwiceAtOnce", async () => {
        await failNow();
        await failNow();
        await pause(1200);
      });
      moments.timesAtOnce = scanLogLatest(reviewed, "scan.not_started").fields.times;
      const nothingToDo = async (isAfterConfirm) => {
        ready();
        queueTable.todo = [];
        await maybeStart({ isAfterConfirm });
      };
      await say("silentTwice", async () => {
        await nothingToDo(false);
        await nothingToDo(false);
      });
      await say("silentAfterConfirm", () => nothingToDo(true));
      await say("noFramesYet", async () => {
        const known = frames;
        frames = [];
        stripTasksById.set(9990, { id: 9990, kind: "preview", closed: 0, frames: [], state: "running" });
        ready();
        await maybeStart();
        stripTasksById.delete(9990);
        frames = known;
      });
    } finally {
      cur = reviewed;
      qSync = realSync;
      queueTable = { ...realTable, key: "stale" };
      countdownMs = realCountdownMs;
      await qSync();
    }
    return moments;
  });

  out.drops = await inPage(async () => {
    const real = ft.t, removals = [],
      saidOf = () => (scanLogsNotStarted.has("drops") ? scanLogsNotStarted.get("drops").waiting : []).filter((e) => e.topic === "file.dropped"),
      dirWhere = (isRemovalRefused) => ({
        getFileHandle: async () => ({ createWritable: async () => ({ write: async () => {}, close: async () => {}, abort: async () => {} }) }),
        removeEntry: async (name) => {
          await new Promise((resolve) => clockAfter(20, resolve));
          removals.push([name, saidOf().length]);
          if (isRemovalRefused) throw new DOMException("in use", "NoModificationAllowedError");
        },
      }),
      thumbs = { getFileHandle: async () => { throw new DOMException("full", "QuotaExceededError"); }, removeEntry: async () => {} },
      writerOf = (n, isRemovalRefused) => {
        const out = dirWhere(isRemovalRefused);
        return { q: { s: "drops", id: 0, boot: 0, halt: 1, n: 1, td: { state: "done" }, dir: { out, thumbs } }, out,
                 f: { n, base: "x_" + n, dng: null, jpg: null, heightRows: 0 } };
      };
    ft.t = (op, ...rest) => (op === "jpegEnd" ? Promise.resolve({ jpg: [1], thumb: [1] }) : real(op, ...rest));
    try {
      for (const isRemovalRefused of [false, true]) {
        const dng = writerOf(isRemovalRefused ? 2 : 1, isRemovalRefused);
        dng.f.dng = { h: 0, sink: await fileSink(dng.out, "dng" + isRemovalRefused) };
        dng.q.fs = [dng.f];
        await wrDrop(dng.q, dng.f, "a test");
        const jpeg = writerOf(isRemovalRefused ? 4 : 3, isRemovalRefused);
        jpeg.f.jpg = { h: 0, sink: await fileSink(jpeg.out, "jpeg" + isRemovalRefused) };
        await wrJpegDrop(jpeg.q, jpeg.f, "a test");
        const thumb = writerOf(isRemovalRefused ? 6 : 5, isRemovalRefused);
        thumb.f.jpg = { h: 1, sink: await fileSink(thumb.out, "thumb" + isRemovalRefused) };
        await wrJpegClose(thumb.q, thumb.f);
      }
    } finally {
      ft.t = real;
      lastWordByFrame.clear();
      for (const n of [1, 2]) framesToRetry.delete(n);
    }
    return { removals: removals.map(([, saidBefore]) => saidBefore), said: saidOf().map(({ fields }) => [fields.frame, fields.removed]) };
  });

  out.firstLook = await inPage(() => {
    const listed = (id, kind, strip) => ({ id, kind, name: "test", strip, frames: [], state: "running" }),
      tasks = [listed(9201, "preview", "look.posted"), listed(9202, "preview", "look.found")],
      followed = bootWhoseTasksWeFollow;
    scansWhosePreviewWePosted.add("look.posted");
    bootWhoseTasksWeFollow = null;
    queueHeard({ boot: lastQ.boot, tasks });
    taskStatesSay({ boot: lastQ.boot, tasks });
    bootWhoseTasksWeFollow = followed;
    return tasks.map(({ id }) => taskStateLine(lastQ.boot, id).fields.found ?? false);
  });
  out.withoutControl = await inPage(() => {
    const token = sessionToken, openEditor = ed;
    sessionToken = "";
    ed = { id: "edited.preview1" };
    try {
      onLine("control taken over: the job ends", 0);
      onLine("words of a task", 9006);
    } finally {
      sessionToken = token;
      ed = openEditor;
    }
    return scanLogsNotStarted.get("edited.preview1")?.waiting.map((e) => [e.topic, e.fields.text]);
  });
  await inPage(async () => {
    const running = (id, strip) => ({ id, kind: "scan", name: "open", strip, frames: [7], state: "running" }),
      [folder] = cur.split(".preview");
    await onQueue({ ...lastQ, tasks: [running(9101, "other"), running(9102, folder + ".preview2")] });
    await new Promise((resolve) => clockAfter(300, resolve));
  });
  out.restarted = await inPage(async () => {
    const { boot } = lastQ;
    scanQueuedSay(cur, { id: 9014, name: "cleared", frames: [1], body: {} }, { plannedLine: null, decisionLines: [], focusLines: [] });
    queuedTasksCleared(boot);
    await onQueue({ ...lastQ, boot: boot + 1, tasks: [] });
    const lines = scanLogsNotStarted.get("other").waiting.slice(-2),
      [folder] = cur.split(".preview"),
      restartedHere = scanLogLatest(cur, "server.restarted");
    return { from: boot, to: boot + 1,
             sibling: scanLogsNotStarted.get(folder + ".preview2").waiting.map((e) =>
               ({ topic: e.topic, to: e.fields.to, isCausedByTheRestart: e.causes.includes(restartedHere) })),
             other: lines.map((e) => ({ topic: e.topic, to: e.fields.to, task: e.fields.task, isCausedByTheRestart: e.causes.includes(lines[0]) })) };
  });
  out.afterRestart = await scanLogNow();
  out.nothingOpen = await inPage(async () => {
    const opened = openScan, said = [], real = st;
    openScan = null;
    st = (text) => said.push(text);
    try {
      return { isChanged: await undecideAsItOpens("none", lib.dir), said };
    } finally {
      st = real;
      openScan = opened;
    }
  });
}

const EDITOR_LOG_ID = "2026-11-26_001";
const EDITOR_LOG_ACTIONS = ["left", "right", "prev", "next", "esc", "reset", "c+", "c-", "m+", "m-", "y+", "y-", "d+", "d-"];
async function editorLogLines(id) {
  await ev(`scanLogFlush(${JSON.stringify(id)})`);
  return inPage((folder) => __log.lines(folder).catch(() => []), id);
}
async function editorReady(n) {
  await until(`ed&&ed.ready&&ed.n===${n}&&!vw.renderingFrameKey`, "the editor ready on frame " + n, 120000);
}
async function editorLogGrowsAfter(id, before, what) {
  for (let waited = 0; waited < 20000; waited += 250) {
    const lines = await editorLogLines(id);
    if (lines.length > before) {
      await sleep(1000);
      return editorLogLines(id);
    }
    await sleep(250);
  }
  throw new Error("no new line in the log after " + what);
}
const EDITOR_SETTINGS = `ed&&ed.frame?{film:ed.scan.emulsion,paper:ed.scan.paper,cmyd:ed.frame.cmyd.slice(),
  tone:ed.frame.tone.slice(),rotate:ed.frame.rotate,dust:!!ed.frame.dust,noise:ed.frame.detail.nr_sensor>0}:null`;
async function editorLogUse(out, id, name, act) {
  const before = (await editorLogLines(id)).length,
    was = await ev(EDITOR_SETTINGS);
  await act();
  const lines = await editorLogGrowsAfter(id, before, name);
  out.push({ name, before, was, is: await ev(EDITOR_SETTINGS), topics: lines.slice(before).map((l) => l.topic),
             lines: lines.slice(before) });
}
async function editorlog(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  await libPut(R().lib, "lib");
  await ev('window.__pick="lib";libPick().then(()=>lib.state)');
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(3), "the viewer", 60000);
  await scanLogTab([]);
  const other = "2026-11-26_002";
  await ev(`openScanId=${JSON.stringify(EDITOR_LOG_ID)}`);
  await ev(`(async()=>{const id=${JSON.stringify(EDITOR_LOG_ID)};await scanLogStart(id,false);
    scanLog(id,"frame.detected",{frame:2,box:[1,2,3,4]});await scanLogFlush(id)})()`);
  const reviewLinesBefore = await editorLogLines(EDITOR_LOG_ID);
  await ev(`edOpen(${JSON.stringify(other)}, 1)`);
  await editorReady(1);
  await slideOneStep("ed-keys", "Cyan");
  out.otherLines = await editorLogGrowsAfter(other, 0, "an edit of the other scan");
  out.reviewLinesBefore = reviewLinesBefore;
  out.reviewLinesAfter = await editorLogLines(EDITOR_LOG_ID);
  await ev("edClose()");
  await ev('openScanId=""');
  await until(VW_DRAWN(3), "the viewer after the other scan", 30000);

  await ev(`edOpen(${JSON.stringify(EDITOR_LOG_ID)}, 2)`);
  await editorReady(2);
  out.controls = await ev(`[...document.querySelectorAll("#ed button,#ed select,#ed input,#ed a[id]")]
    .map((e)=>e.id||e.getAttribute("aria-label"))`);
  const used = (out.used = []),
    use = (name, act) => editorLogUse(used, EDITOR_LOG_ID, name, act),
    click = (name) => ev(`(document.getElementById(${JSON.stringify(name)})||document.querySelector('[aria-label=${JSON.stringify(name)}]')).click()`),
    choose = (id) => ev(`(()=>{const s=document.getElementById(${JSON.stringify(id)});
      const o=[...s.options].find((x)=>x.value!==s.value);s.value=o.value;s.dispatchEvent(new Event("change"))})()`),
    filmAndPaper = ["ed-film", "ed-paper"];
  for (const id of filmAndPaper) await use(id, () => choose(id));
  await editorReady(2);
  const sliders = [...COLOUR_SLIDERS, ...TONE_SLIDERS];
  for (const name of ["ed-tl", "ed-tr", "ed-cmp", ...sliders, ...SLIDER_BUTTONS, "ed-reset", "ed-nr"]) {
    await use(name, () => (sliders.includes(name) ? slideOneStep("ed-keys", name) : click(name)));
    await editorReady(2);
  }
  await use("ed-render", () => click("ed-render"));
  await until('vw.renderingFrameKey===""', "the render over", 120000);
  await editorReady(2);
  const rendered = used[used.length - 1],
    afterRender = (await editorLogLines(EDITOR_LOG_ID)).slice(rendered.before);
  Object.assign(rendered, { lines: afterRender, topics: afterRender.map((l) => l.topic) });
  await use("ed-dust", () => click("ed-dust"));
  await until("ed&&ed.ready&&ed.dustState!==\"busy\"", "dust settled", 60000);
  await use("ed-prev", () => click("ed-prev"));
  await editorReady(1);
  await use("ed-next", () => click("ed-next"));
  await editorReady(2);
  await use("ed-close", () => click("ed-close"));
  await ev(`edOpen(${JSON.stringify(EDITOR_LOG_ID)}, 2)`);
  await editorReady(2);

  out.keyNames = await ev(`Object.entries(KM.keys.qwerty).filter(([k,a])=>${JSON.stringify(EDITOR_LOG_ACTIONS)}.includes(a)).map(([k,a])=>[k,a])`);
  const byKey = (out.byKey = []);
  const order = (a) => EDITOR_LOG_ACTIONS.indexOf(a) + (a === "esc" ? 100 : 0);
  for (const [key, action] of [...out.keyNames].sort((x, y) => order(x[1]) - order(y[1]))) {
    await editorLogUse(byKey, EDITOR_LOG_ID, action + " " + key, async () => {
      await ev(`document.body.dispatchEvent(new KeyboardEvent("keydown",{key:${JSON.stringify(key)},bubbles:true}))`);
    });
    if (action === "esc") break;
    await editorReady(await ev("ed.n"));
  }
}

const HOLD_THE_ENGINE = `(()=>{const ask=ft.t;window.__held={};window.__unhandled=[];
  addEventListener("unhandledrejection",(e)=>__unhandled.push(String(e.reason&&e.reason.message||e.reason)));
  window.__hold=(op)=>{const h=__held[op]={asked:0};h.over=new Promise((y)=>h.release=()=>{delete __held[op];y()})};
  window.__refuse="";
  ft.t=(op,...a)=>{if(op===__refuse){__refuse="";return Promise.reject(new Error("refused by the test"))}const h=__held[op];if(!h)return ask(op,...a);h.asked++;return h.over.then(()=>ask(op,...a))}})()`;
async function editoroverlaps(out) {
  await stubFileSystemAccessAsHeadlessChromiumShowsNoPicker("granted", "granted", "", R().sid, false);
  await openLandingAndOutputRows();
  await ev(KIT);
  await libPut(R().lib, "lib");
  await ev('window.__pick="lib";libPick().then(()=>lib.state)');
  await ev('location.hash="#lib"');
  await until(VW_DRAWN(3), "the viewer", 60000);
  await scanLogTab([]);
  await ev(HOLD_THE_ENGINE);
  const id = JSON.stringify(EDITOR_LOG_ID),
    key = Object.fromEntries((await ev("Object.entries(KM.keys.qwerty)")).map(([k, action]) => [action, k])),
    press = (action) => `document.body.dispatchEvent(new KeyboardEvent("keydown",{key:${JSON.stringify(key[action])},bubbles:true}));`,
    click = (control) => `document.getElementById("${control}").click();`,
    choose = (select, value) => `(()=>{const s=document.getElementById("${select}");s.value=${JSON.stringify(value)};s.dispatchEvent(new Event("change"))})();`,
    hold = (op) => ev(`__hold("${op}")`),
    held = (op) => until(`__held.${op}.asked>0`, op + " asked", 20000),
    release = (op) => ev(`__held.${op}.release()`),
    saved = (n) => ev(`edFlush().then(()=>edWriteInFlight).then(()=>scanReadAfterItsWrites(${id})).then((r)=>r.scan.frames.find((f)=>f.n===${n}))`),
    open = async (n) => {
      await ev(`edOpen(${id}, ${n})`);
      await editorReady(n);
    },
    actions = async () => (await editorLogLines(EDITOR_LOG_ID)).filter((l) => l.by || l.topic.startsWith("develop."));
  const during = async (name, wanted, act) => {
    const before = (await actions()).length,
      linesBefore = (await editorLogLines(EDITOR_LOG_ID)).length;
    await act();
    for (let waited = 0; waited < 8000 && (await actions()).length < before + wanted; waited += 250) await sleep(250);
    await sleep(500);
    out[name] = { lines: (await actions()).slice(before), all: (await editorLogLines(EDITOR_LOG_ID)).slice(linesBefore), settings: await ev(EDITOR_SETTINGS), unhandled: await ev("__unhandled.splice(0)") };
  };
  await open(2);
  await ev(click("ed-reset"));
  await until("ed.frame.cmyd.every((c)=>c===0)&&ed.ready", "a reset frame");
  await ev(press("c+") + press("c+") + press("c+"));
  await until("ed.frame.cmyd[0]===3", "three clicks");
  await sleep(1000);
  await during("resetThenColour", 2, async () => {
    await hold("lookSet");
    await ev(click("ed-reset"));
    await held("lookSet");
    await ev(press("c+"));
    await release("lookSet");
  });
  await during("plusThenMinus", 2, () => ev(press("c+") + press("c-")));
  await ev(press("c-"));
  await sleep(500);
  const films = await ev('[...document.getElementById("ed-film").options].map((o)=>o.value).filter((v)=>v!==ed.scan.emulsion).slice(0,2)');
  out.films = [await ev("ed.scan.emulsion"), ...films];
  await during("filmTwice", 2, async () => {
    await hold("lookSet");
    await ev(choose("ed-film", films[0]) + choose("ed-film", films[1]));
    await release("lookSet");
  });
  await during("noiseTwice", 2, async () => {
    out.noiseWas = await ev("ed.frame.detail.nr_sensor>0");
    await hold("printRules");
    await ev(click("ed-nr") + click("ed-nr"));
    await release("printRules");
  });
  const toTheMostClicks = async () => {
    await ev("ed.frame.cmyd=[296,0,0,0]");
    await ev(press("c+"));
    await until("ed.kept?ed.kept['frame.colour'][0]===297:ed.frame.cmyd[0]===297", "the most clicks", 20000);
    await sleep(500);
  };
  await toTheMostClicks();
  await during("refused", 1, () => ev(press("c+")));
  await during("refusedThenColour", 2, async () => {
    await hold("lookSet");
    await ev(press("c+") + press("c-"));
    await release("lookSet");
  });
  await ev(click("ed-reset"));
  await until("ed.frame.cmyd.every((c)=>c===0)", "reset after the limit");
  await sleep(500);
  const blackAndWhite = await ev('ems.find((film)=>film.mode==="bw").id'),
    record = () => ev(`edFlush().then(()=>edWriteInFlight).then(()=>scanReadAfterItsWrites(${id})).then(({scan})=>{
      const f=scan.frames.find((x)=>x.n===2);return {film:scan.emulsion,cmyd:f.cmyd,noise:f.detail.nr_sensor>0}})`),
    secondRefused = (name, wanted, asked, between) => during(name, wanted, async () => {
      await hold("lookSet");
      await ev("window.__first=__held.lookSet");
      await ev(press("c+"));
      await until("__first.asked>0", "the first edit asked", 20000);
      await hold("lookSet");
      await ev("window.__second=__held.lookSet");
      await ev(asked);
      await until("__second.asked>0", "the second edit asked", 20000);
      await ev("__first.release()");
      await until("ed.changesUnderWay.length<2", "the first edit made", 20000);
      await sleep(300);
      out[name + "Between"] = await record();
      await between();
      await ev("__second.release()");
    });
  await ev("ed.frame.cmyd=[296,0,0,0]");
  await secondRefused("secondRefused", 2, press("c+"), async () => {});
  out.secondRefused.record = await record();
  await ev("ed.frame.cmyd=[296,0,0,0]");
  await secondRefused("secondRefusedAndNotSaved", 2, press("c+"), () =>
    ev('window.__write=scanWrite;scanWrite=()=>Promise.reject(new Error("the disk is full"))'));
  out.secondRefusedAndNotSaved.said = await ev('document.getElementById("ed-say").textContent');
  await ev("scanWrite=window.__write");
  await ev("ed.frame.cmyd=[296,0,0,0]");
  await secondRefused("closedBeforeTheRefusal", 3, press("c+"), async () => {
    await ev(click("ed-close"));
    await until("ed===null", "closed", 20000);
  });
  out.closedBeforeTheRefusal.record = await record();
  await open(2);
  await ev("ed.frame.cmyd=[296,0,0,0]");
  const chooseAFilmTheEngineRefuses = `document.getElementById("ed-film").add(new Option(${JSON.stringify(blackAndWhite)}));` +
    choose("ed-film", blackAndWhite);
  await secondRefused("filmRefusedOnAnotherFrame", 4, chooseAFilmTheEngineRefuses, async () => {
    await ev(press("prev"));
    await until("ed&&ed.n===1", "the other frame", 20000);
  });
  out.filmRefusedOnAnotherFrame.record = await record();
  out.blackAndWhite = blackAndWhite;
  await open(2);
  await ev(click("ed-reset"));
  await sleep(500);
  await ev(click("ed-nr"));
  await sleep(500);
  out.noiseBeforeTheRefusedReset = (await record()).noise;
  await during("resetRefused", 2, () => ev(`__refuse="lookSet";${click("ed-reset")}`));
  out.resetRefused.record = await record();
  await ev(click("ed-reset"));
  await until("ed.frame.cmyd.every((c)=>c===0)", "reset after the refusals");
  await sleep(500);
  await during("closedDuringAnEdit", 2, async () => {
    await hold("lookSet");
    await ev(press("c+") + click("ed-close"));
    await release("lookSet");
  });
  out.closedDuringAnEdit.saved = (await saved(2)).cmyd;
  await open(2);
  await during("closedDuringTwoEdits", 3, async () => {
    await hold("lookSet");
    await ev(press("c+") + press("c+") + click("ed-close"));
    await release("lookSet");
  });
  out.closedDuringTwoEdits.saved = (await saved(2)).cmyd;
  await open(2);
  await during("anotherFrameDuringAnEdit", 3, async () => {
    await hold("lookSet");
    await ev(press("c+") + press("prev"));
    await editorReady(1);
    await release("lookSet");
  });
  out.anotherFrameDuringAnEdit.saved = (await saved(2)).cmyd;
  await open(2);
  await during("savedWithAnotherEditThenClosed", 3, async () => {
    await hold("lookSet");
    await ev(press("c+") + click("ed-dust") + click("ed-close"));
    await release("lookSet");
  });
  out.savedWithAnotherEditThenClosed.saved = (await saved(2)).cmyd;
  await open(2);
  await during("closedDuringAReset", 4, async () => {
    await hold("printRules");
    await ev(click("ed-nr") + click("ed-reset") + click("ed-close"));
    await release("printRules");
  });
  await during("whileOpening", 9, async () => {
    await hold("libraryFrame");
    await ev(`void edOpen(${id}, 1)`);
    await held("libraryFrame");
    await ev(press("c+") + press("next") + press("right"));
    await hold("lookBegin");
    await release("libraryFrame");
    await held("lookBegin");
    await ev(press("c+") + press("right") + press("reset") + "void edDust(true);void edNr(true)");
    await release("lookBegin");
    await editorReady(1);
  });
  await during("overtaken", 4, async () => {
    await hold("lookEnd");
    await ev(press("next"));
    await held("lookEnd");
    await ev(press("next"));
    await until("__held.lookEnd.asked>1", "the second opening", 20000);
    await release("lookEnd");
    await editorReady(2);
  });
  await during("closedWhileOpening", 3, async () => {
    await hold("lookEnd");
    await ev(press("prev"));
    await held("lookEnd");
    await ev(press("esc"));
    await until("__held.lookEnd.asked>1", "the closing", 20000);
    await release("lookEnd");
    await until('document.getElementById("ed").hidden', "the editor closed", 20000);
  });
  await during("afterAFailedOpening", 2, async () => {
    await ev(`edOpen(${id}, 5)`);
    await ev(press("m+"));
  });
  await ev(click("ed-close"));
  await until('ed===null&&document.getElementById("ed").hidden', "closed after the failed opening", 20000);
  await sleep(500);
  await during("editPressedTwice", 2, async () => {
    await ev(`void edOpen(${id},1);void edOpen(${id},2)`);
    await editorReady(2);
  });
  await during("notSaved", 3, async () => {
    await ev(`window.__write=scanWrite;scanWrite=()=>Promise.reject(new Error("the disk is full"));${click("ed-dust")}${click("ed-render")}`);
    await until('document.getElementById("ed-say").textContent.startsWith("not kept")', "the failed save", 20000);
    await ev("scanWrite=window.__write");
  });
  await ev(HOLD_A_SLIDER);
  await ev(click("ed-reset"));
  await until("[...ed.frame.cmyd,...ed.frame.tone].every((c)=>c===0)", "a frame at 0");
  await sleep(1000);
  const slide = (name, values) => `window.__s=__slider("ed-keys","${name}");__s.down();__s.to(${values});`;
  await during("dragged", 1, () => dragSlider("ed-keys", "Shadows", 0.5, 0.75));
  await during("draggedAColour", 1, () => dragSlider("ed-keys", "Cyan", 0.5, 0.75));
  await during("draggedBack", 1, () => dragSlider("ed-keys", "Whites", 0.5, 0.8, 0.5));
  await during("doubleClicked", 1, async () => {
    await ev(slide("Shadows", "100") + "__s.up()");
    await sleep(500);
    await doubleClickSlider("ed-keys", "Shadows", 0.99);
  });
  await during("pressedOnASlider", 2, async () => {
    await ev(`document.querySelector('#ed-keys input[aria-label="Blacks"]').focus()`);
    for (const wanted of [1, 2]) {
      await pressRealKey("ArrowRight");
      await until("ed.frame.tone[0]===" + wanted, "a step", 20000);
    }
    await ev("document.activeElement.blur()");
  });
  await during("dragRefused", 1, () => ev(`__refuse="lookSet";${slide("Blacks", "30")}__s.up()`));
  await during("lastStepOfADragRefused", 1, async () => {
    await ev(slide("Blacks", "30,40"));
    await sleep(500);
    await ev('__refuse="lookSet";__s.to(50);__s.up()');
  });
  await during("resetBoth", 2, () => ev(click("ed-reset")));
  await during("resetTheToneAlone", 2, async () => {
    await ev(slide("Blacks", "10") + "__s.up()");
    await sleep(500);
    await ev(click("ed-reset"));
  });
  await during("greyedDuringADrag", 1, async () => {
    await ev(slide("Blacks", "3,5"));
    await sleep(500);
    await ev('vw.renderingFrameKey="another/1";edCtrls().then(()=>{vw.renderingFrameKey="";return edCtrls()})');
  });
  await during("filmDuringADrag", 2, async () => {
    await ev(slide("Blacks", "6,9"));
    await sleep(500);
    await ev(choose("ed-film", await ev('[...document.getElementById("ed-film").options].map((o)=>o.value).find((v)=>v!==ed.scan.emulsion)')));
  });
  await ev(click("ed-reset"));
  await until("ed.frame.tone.every((c)=>c===0)", "a tone at 0");
  await sleep(1000);
  await during("anotherFrameDuringADrag", 3, async () => {
    await ev(slide("Blacks", "10,20"));
    await sleep(500);
    await ev(press("prev"));
    await editorReady(1);
  });
  await open(2);
  await during("closedDuringADrag", 2, async () => {
    await ev(slide("Blacks", "24,25"));
    await sleep(500);
    await ev(press("esc"));
    await until('ed===null&&document.getElementById("ed").hidden', "closed during a drag", 20000);
  });
  out.closedDuringADrag.saved = (await saved(2)).tone;
  await open(2);
  await during("closedBeforeADragWasMade", 2, async () => {
    await hold("lookSet");
    await ev(slide("Blacks", "26,27") + press("esc"));
    await release("lookSet");
  });
  await open(2);
  await during("developedDuringADrag", 4, async () => {
    await ev(slide("Whites", "5,6"));
    await sleep(500);
    await ev(click("ed-render"));
    await until('vw.renderingFrameKey===""', "developed", 120000);
  });
  await editorReady(2);
  await during("developedByTheReviewAndTheEditor", 7, async () => {
    await ev(`void vwRender(${id},1);void vwRender(${id},2);void edRender()`);
    await until('vw.renderingFrameKey===""', "both developed", 120000);
  });
  await editorReady(2);
  await during("back", 1, async () => {
    await ev("history.back()");
    await until('location.hash!=="#lib"&&document.getElementById("ed").hidden', "the page before the library", 20000);
  });
}

const REVIEW_CONTROLS_ON_THE_PAGE = () => {
  const name = (el) => el.id || el.getAttribute("aria-label");
  return [...document.querySelectorAll("#rv :is(button,select,input,a[id]),#tko,#add")].map(name);
};
async function scanlogcontrols(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await scanLogTab([]);
  await quiet();
  const folder = await ev("location.hash.slice(3)"),
    used = (out.used = {}),
    linesOfEachUse = (out.linesOfEachUse = {}),
    linesNow = () => inPage(async (f) => {
      await scanLogFlush(cur);
      return __log.lines(f);
    }, folder),
    use = async (name, run, waitMs = 15000) => {
      const before = (await linesNow()).length;
      await run();
      let actions = [];
      for (const start = Date.now(); !actions.length && Date.now() - start < waitMs; await sleep(100))
        actions = (await linesNow()).slice(before).filter((line) => line.by);
      await ev("lastEditStep");
      await ev("decisionQueue");
      await ev("queueChangesInTurn");
      const lines = (await linesNow()).slice(before).filter((line) => line.by);
      used[name] = [...(used[name] || []), ...lines];
      linesOfEachUse[name] = [...(linesOfEachUse[name] || []), lines];
    },
    press = (id) => use(id, () => click(id)),
    change = (id, value) => use(id, () => ev(`(()=>{const e=document.getElementById("${id}");e.value=${value};e.dispatchEvent(new Event("change"))})()`)),
    another = (id) => `[...document.getElementById("${id}").options].map(o=>o.value).find(v=>v!==e.value)`;

  await ev("keymapShow()");
  out.controls = await ev("(" + REVIEW_CONTROLS_ON_THE_PAGE.toString() + ")()");
  await ev('document.getElementById("km").hidden=true');
  out.keys = await ev("KM.keys.qwerty");
  out.ctrlKeys = await ev("KM.ctrl.qwerty");

  await pick(1);
  const boxesByFrame = "Object.fromEntries(frames.map(f=>[f.n,frameBox(f)]))";
  out.boxesFirst = await ev(boxesByFrame);
  await use("drag right edge", () => dragSelectedRightEdgeLeft(40));
  await press("un");
  await ev("turn(90)");
  await quiet();
  await use("drag right edge of a turned frame", () => dragSelectedRightEdgeLeft(20));
  await press("un");
  out.boxesUndone = await ev(boxesByFrame);
  await press("rd");
  await press("un");
  await ev("turn(-90)");
  await quiet();
  await use("crop outside the holder", () => ev("(()=>{const f=frame(sel);return crop(f,{x:f.x,y:-60,w:f.w,h:f.h},\"whole\")})()"));
  await press("un");
  await use("crop refused", () => ev("(()=>{const f=frame(sel);return crop(f,{x:f.x,y:f.y,w:-5,h:f.h},\"whole\")})()"));

  for (const name of [...COLOUR_SLIDERS, ...TONE_SLIDERS]) await use(name, () => slideOneStep("keys", name));
  for (const name of SLIDER_BUTTONS) await use(name, () => clickSliderButton("keys", name));
  await use("w", () => key("w"));
  for (const id of ["tl", "tr", "zm", "ffast", "fdmax", "fprobe", "fdust", "fnr"]) await press(id);
  await ev("toggleZoom()");
  await change("name", '"dog"');
  await use("name typed by key", () => ev(`(()=>{const e=document.getElementById("name");e.focus();e.select();document.execCommand("insertText",false,"cat");
    e.dispatchEvent(new KeyboardEvent("keydown",{key:"Enter",bubbles:true}))})()`));
  await quiet();
  await change("pfilm", another("pfilm"));
  await quiet();
  await change("ppaper", another("ppaper") + '||""');
  await change("fppi", another("fppi"));
  await press("kh");
  await change("kp", '"dvorak"');
  await ev('ls("keys","qwerty")');
  await press("kx");
  await press("next");
  await press("prev");
  await use("frame label", () => ev('document.querySelectorAll("#flab .fl")[2].click()'));
  await use("tap on the strip", async () => {
    const [l, t, k] = await liveK(), f = await ev("frame(2)");
    for (const type of ["mousePressed", "mouseReleased"]) await mouse(type, l + (f.x + f.w / 2) * k, t + (f.y + f.h / 2) * k);
  });
  await press("sp");
  await press("mg");
  await pick(6);
  await ev("stepInStripOrder(1)");
  await use("next on the last", () => click("next"));
  await use("merge the last", () => key("v"));
  const last = await ev("frame(6)"), beside = Math.round(last.x + last.w + 12);
  await use("drag on the strip", () => dragLive(beside, Math.round(last.y + last.h + 8), beside + 150, Math.round(last.y + last.h + 78)));
  await quiet();
  await press("un");
  await quiet();

  for (const [k, action] of Object.entries(out.keys)) {
    await pick(2);
    if (action === "esc") await ev("keymapShow()");
    if (action === "reset") await ev("click(0,1)").then(() => quiet(100));
    if (action === "undo") await ev("decide('confirmed').then(()=>pick(2))");
    await use("key " + k, async () => {
      await key(k);
      if (action === "name")
        await ev('(()=>{const e=document.activeElement;e.value="bird";e.dispatchEvent(new KeyboardEvent("keydown",{key:"Enter",bubbles:true}))})()');
    });
  }
  await ev("zoomed&&toggleZoom()");
  for (const k of Object.keys(out.ctrlKeys)) await use("ctrl " + k, () => ctrlKey(k));
  await quiet();

  for (const n of [1, 2, 3, 4, 5, 6]) {
    await pick(n);
    await ev('decide("skipped")');
  }
  await quiet();
  await ev("dustSet(1,false)");
  await until("!pvDusting.size&&!frames.some(f=>dustOf(f.n))", "the dust network at rest before the preview is repeated");
  await ev("endCountdown()");
  await until(AGAIN_OFFERED, "Retry preview offered", 30000);
  const previewId = await ev('Math.max(...[...stripTasksById.values()].filter(j=>j.kind==="preview").map(j=>j.id))');
  await ev('lastQ={...lastQ,tasks:lastQ.tasks.map(t=>t.kind==="preview"?{...t,state:"failed",reason:"unrecognized holder"}:t)};addButtonShow()');
  await until(HOLDER_OFFERED_TO_PREVIEW_AGAIN, "the holders offered");
  await change("againholder", another("againholder"));
  await press("again");
  await until('[...stripTasksById.values()].some(j=>j.kind==="preview"&&j.id>' + previewId + ")", "previewed again", 30000);
  await previewEnd();
  await quiet();
  await pick(1);
  await press("ok");
  await until("!!cancelCountdown", "the countdown");
  await press("tc");
  await pick(1);
  await press("skip");
  await ev("frameSet(1,525,0)");
  await quiet();

  await holdQueueHead(out);
  await ev("countdownMs=300");
  await pick(1);
  await ev('decide("confirmed")');
  await until('jobOf(1)&&jobOf(1).state==="queued"', "1 queued", 20000);
  await pick(1);
  await use("split a queued frame", () => key("c"));
  await until(SHOWN("clr"), "clear queue shown", 20000);
  await press("clr");
  await until("!jobOf(1)", "queue cleared", 20000);
  await releaseQueueHead(out);
  await pick(1);
  await ev('decide("confirmed")');
  await until('task&&task.kind==="scan"&&task.state==="running"&&' + STOP_ENABLED, "frame 1 scanning", 60000);
  await ev(COUNTDOWN_NEVER_ENDS);
  await pick(2);
  await ev('decide("confirmed")');
  await until("!!cancelCountdown", "frame 2 about to start");
  await press("stop");
  await ev("pick(2).then(()=>decide('skipped'))");
  await until("[...stripTasksById.values()].every(j=>j.closed)", "stopped", 60000);
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev("endCountdown()");
  await ev('dec[4]="confirmed";framesToRetry.add(4);jobs()');
  await until(SHOWN("retryall") + '&&!document.getElementById("retryall").disabled', "retry all offered", 30000);
  await press("retryall");
  await ev('cancelStart();dec[4]="skipped";framesToRetry.delete(4);jobs()');

  await ev("framesWithDngInLibrary.push(3)");
  await until(afterQueueTableSync("started(frame(3))"), "frame 3 scanned");
  for (const [name, answer] of [["dx", "click"], ["dk", "click"], ["key k", "k"], ["dr", "click"], ["key r", "r"]]) {
    await ev("rescan.clear()");
    await pick(3);
    const id = name.startsWith("key") ? "answer by " + name : name;
    await use(id, async () => {
      await dragSelectedRightEdgeLeft(10);
      await until('document.getElementById("dlg").open', "the question");
      if (answer === "click") await click(name);
      else await ev(`document.getElementById("dlg").dispatchEvent(new KeyboardEvent("keydown",{key:"${answer}"}))`);
    });
    await quiet();
  }
  await ev("framesWithDngInLibrary.pop();rescan.clear();endCountdown()");

  await inPage(() => {
    stripTasksById.set(999, { id: 999, kind: "scan", name: "x", frames: [4], closed: 1, td: { retry: { at: Date.now(), ms: 1e6 } } });
    SD.cancel = (td) => (td.retry = null);
    dsShow();
  });
  await press("dsc");
  await ev("stripTasksById.delete(999);dsShow()");
  await ev('__perm[0]="prompt";__perm[1]="denied";libReady().then(()=>0);0');
  await until(SHOWN("alw"), "allow shown");
  await ev('document.getElementById("alw").click()');
  await until('/refused access/.test(document.getElementById("rst").textContent)', "folder refused");
  await ev('__perm[1]="granted"');
  await press("alw");

  await ev("dustSet(1,false)");
  await until("!pvDusting.size&&!frames.some(f=>dustOf(f.n))", "the dust network at rest before the next preview");
  await ev("endCountdown()");
  await use("add while a scan starts", () => ev("startingScan=true;addScanFromReview();startingScan=false"));
  await until(ADD_ENABLED, "add scan offered", 30000);
  await keepAScanOfPreview1(folder);
  await press("add");
  await until("!startingScan&&openScanId.endsWith('.preview2')&&frames.length>0&&!pvOpen()&&scanHasPageJob", "the second preview", 90000);
  await quiet();
  await ev("window.confirm=()=>false");
  await use("take over refused", () => click("tko"));
  await ev("window.confirm=()=>true");
  await press("tko");
  out.lines = await linesNow();
}

const REFUSE_AND_HOLD_WHAT_THE_TEST_NAMES = () => {
  const askEngine = ft.t, askServer = window.fetch;
  window.__refusedOps = {};
  window.__answers = {};
  window.__heldOps = new Set();
  window.__held = null;
  window.__holdOps = (...ops) => {
    __heldOps = new Set(ops);
    window.__held = {};
    __held.over = new Promise((resolve) => (__held.release = resolve));
  };
  window.__releaseOps = () => {
    __heldOps = new Set();
    __held.release();
  };
  ft.t = async (op, transfer, ...input) => {
    if (__refusedOps[op] > 0) {
      __refusedOps[op]--;
      throw Object.assign(new Error("refused by the test"), { fromEngine: true, op });
    }
    const wasHeld = __heldOps.has(op) && __held,
      answer = await askEngine(op, transfer, ...input);
    if (wasHeld) await wasHeld.over;
    return op in __answers ? __answers[op] : answer;
  };
  window.__refusedRequest = window.__heldRequest = "";
  window.fetch = async (url, options = {}) => {
    const isOne = (start) => start && ((options.method || "GET") + " " + url).startsWith(start);
    if (isOne(__refusedRequest)) return new Response('{"error":"refused by the test"}', { status: 400 });
    const isHeld = isOne(__heldRequest),
      answer = await askServer(url, options);
    if (isHeld) {
      __heldRequest = "";
      window.__isRequestHeld = true;
      await __held.over;
    }
    return answer;
  };
};
async function scanlogactions(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await scanLogTab([]);
  await inPage(REFUSE_AND_HOLD_WHAT_THE_TEST_NAMES);
  await quiet();
  const folder = await ev("location.hash.slice(3)"),
    did = (out.did = {}),
    linesOf = (f) => inPage(async (name) => {
      await scanLogFlushAll();
      return __log.lines(name);
    }, f),
    actionsOf = async (f) => (await linesOf(f)).filter((line) => line.by),
    use = async (name, run, quietMs = 300) => {
      const before = (await actionsOf(folder)).length;
      await (typeof run === "string" ? ev("(async()=>{" + run + "})()") : run());
      for (const queue of ["lastEditStep", "decisionQueue", "queueChangesInTurn"]) await ev(queue + ".catch(()=>0)");
      await quiet(quietMs);
      did[name] = (await actionsOf(folder)).slice(before);
    },
    cropOf = (n, change) => `(()=>{const f=frame(${n});return crop(f,{x:f.x,y:f.y,w:f.w,h:f.h,${change}},"whole")})()`,
    makeTheQueueStale = (n) => `framesToRetry.has(${n})?framesToRetry.delete(${n}):framesToRetry.add(${n})`;

  await until(AGAIN_OFFERED, "Retry preview offered", 30000);
  await use("a refused preview again", async () => {
    await ev('__refusedRequest="POST /api/tasks";document.getElementById("again").click()');
    await until('/refused by the test/.test(document.getElementById("rst").textContent)', "preview again refused");
    await ev('__refusedRequest="";jobBeforePreviewAgain=""');
  });
  await ev('st("")');

  await pick(1);
  out.others = await ev(`(()=>{const v=(id)=>[...document.getElementById(id).options].map(o=>o.value).filter(v=>v!==document.getElementById(id).value);
    return {film:v("pfilm"),filmFirst:film.emulsion}})()`);
  const [filmB, filmC] = out.others.film;
  await use("two films at once", `await Promise.all([setFilm("printEmulsion","${filmB}"),setFilm("printEmulsion","${filmC}")])`);
  await use("a film that drops clicks", `__answers.printEmulsion=2;await setFilm("printEmulsion","${filmB}");delete __answers.printEmulsion`);
  out.papers = await ev(`[...document.getElementById("ppaper").options].map(o=>o.value).filter(Boolean)`);
  out.paperFirst = await ev("film.paper");
  await use("two papers at once", `await Promise.all([setFilm("printPaper","${out.papers[0]}"),setFilm("printPaper","${out.papers[1]}")])`);
  await use("two names at once", 'const e=document.getElementById("name");e.value="one";setName();e.value="two";setName()');
  await use("a name during a film choice", `const e=document.getElementById("name");setFilm("printEmulsion","${filmC}");e.value="three";setName()`);

  await use("a drag", cropOf(1, "w:f.w-30"));
  await use("an undo and a move at once", "undoEdit(-1);" + cropOf(1, "w:f.w-50"));
  await use("confirm after a move", 'decide("confirmed")');
  await pick(1);
  await use("a refused move", cropOf(1, "w:-5"));
  await pick(1);
  await use("confirm after a refused move", 'framesToRetry.add(1);decide("confirmed")');
  await pick(1);
  await use("undo the move", "undoEdit(-1)");
  await use("skip after an undo", 'decide("skipped")');
  await pick(1);
  await use("redo the move", "undoEdit(1)");
  await use("confirm after a redo", 'decide("confirmed")');

  await pick(2);
  await use("a drag out of the holder", "await " + cropOf(2, "y:-60"));
  out.engineBox2 = await ev('ft("jobJson",meta).then(r=>frameBox(r.frames.find(f=>f.n===2)))');
  out.pageBox2 = await ev("[frame(2).x,frame(2).y,frame(2).w,frame(2).h]");
  await use("confirm the kept box", 'decide("confirmed")');
  await pick(5);
  await use("split another frame", "splitFrame()");
  await use("confirm a split frame", 'decide("confirmed")');
  await pick(5);
  await use("merge it again", "mergeNext()");
  await use("skip a merged frame", 'decide("skipped")');
  await pick(3);
  await use("a move to the same box", cropOf(3, ""));
  await use("a move whose box cannot be read", "const read=boxTheEngineKept;boxTheEngineKept=async()=>{throw new Error('not read')};try{await " +
    cropOf(3, "w:f.w-20") + "}finally{boxTheEngineKept=read}");
  await pick(5);
  await use("a split after a box that could not be read", "splitFrame()");
  await pick(3);
  await use("skip the frame whose box could not be read", 'decide("skipped")');
  await pick(5);
  await ev("mergeNext()");
  await quiet();
  await pick(4);
  await use("a split whose frames cannot be read", "__refusedOps.jobJson=1;await splitFrame().catch(()=>0)");
  await ev("framesReadAfterAnEdit().then(()=>pick(4))");
  await use("merge that one", "mergeNext()");

  await pick(1);
  await use("a refused colour", "__refusedOps.clicks=1;click(0,1)");
  await use("a refused colour and another at once", "__refusedOps.clicks=1;click(0,1);click(0,1)");
  await use("a refused turn", "__refusedOps.rotate=1;turn(90)");
  const resyncIsReading = "await new Promise((y)=>setTimeout(y,300))";
  await use("a colour while the refused one is read back",
    `__refusedOps.clicks=1;__holdOps("printGet");click(0,1);${resyncIsReading};click(0,1);__releaseOps()`);
  await use("a refused colour not read back", "__refusedOps.clicks=1;__refusedOps.printGet=1;click(0,1)");
  await use("a colour after that", "click(0,1)");
  await use("colour while the print is read", `__holdOps("printState");const read=printSync();click(1,1);turn(90);
    __refusedOps.printRules=1;document.getElementById("name").value="four";await setName();__releaseOps();await read`);
  await use("reset before its settings load", "window.__reset=PRINT_RESET;PRINT_RESET=null;try{reset()}catch(e){window.__resetThrew=e.message}PRINT_RESET=__reset;printEditGenerations.isPrintRead=1");
  out.resetThrew = await ev("window.__resetThrew||''");
  await use("a colour key without JPEGs", "window.__can=canDevelop;canDevelop=false;asActor('key',()=>act('c+'));asActor('key',()=>act('reset'));canDevelop=__can");
  await use("no higher resolution", "framePpiOverride[1]=99999;resStep(1);delete framePpiOverride[1]");
  await use("a name with no frame", 'sel=0;document.getElementById("name").value="lost";setName();sel=1');
  await use("a resolution that forces fast", 'await frameSet(6,1220,0,"frame.resolution")');
  await pick(1);
  await use("a pick that fails", `framePpiOverride[3]=1220;${makeTheQueueStale(6)};__refusedOps.queue=1;await pickAsAsked(frame(3)).catch(()=>0)`);
  await ev("delete framePpiOverride[3]");
  await use("a decision whose queue read fails", `${makeTheQueueStale(5)};__refusedOps.queue=1;decide("skipped")`);
  await ev("inv.flipped=0;inv.refused=0;drawStrip()");
  await until("invShown()", "the strip printed", 30000);
  await use("strip as scanned", "invToggle()");
  await use("strip printed, refused", "inv.img=null;inv.key='';__refusedOps.stripPrint=1;invToggle()");
  await use("strip after the refusal", "invToggle()");
  await use("strip printed", "invToggle()");

  await ev("Object.assign(dec,{1:'skipped',2:'skipped',3:'skipped',4:'skipped',5:'skipped',6:'skipped'});scanSave();endCountdown()");
  await holdQueueHead(out);
  await ev("countdownMs=300");
  const queueFrame1 = async () => {
    await quiet();
    await pick(1);
    await ev('decide("confirmed")');
    await until('jobOf(1)&&jobOf(1).state==="queued"', "1 queued", 20000);
    await quiet();
    await pick(1);
  };
  await queueFrame1();
  await use("skip then undo a queued frame", 'decide("skipped");pick(1);decide("pending")');
  await queueFrame1();
  await use("skip then undo before the queue is free", `let free;queueChangesInTurn=queueChangesInTurn.then(()=>new Promise((y)=>(free=y)));
    decide("skipped");pick(1);await decide("pending");free()`);
  await queueFrame1();
  await use("a refused take back", async () => {
    await ev('__refusedRequest="DELETE /api/tasks/";decide("skipped")');
    await ev("decisionQueue.then(()=>queueChangesInTurn)");
    await ev('__refusedRequest=""');
  });
  await ev(COUNTDOWN_NEVER_ENDS);
  await pick(1);
  await use("a refused clear queue", async () => {
    await ev('__refusedRequest="DELETE /api/tasks?";clearQ()');
    await ev('queueChangesInTurn.then(()=>{__refusedRequest=""})');
  });
  await use("clear queue twice", "clearQ();clearQ()");
  await until("!jobOf(1)", "queue cleared", 20000);
  await releaseQueueHead(out);
  await ev("endCountdown();countdownMs=300");
  await pick(1);
  const linesBeforeTheStops = (await actionsOf(folder)).length;
  await inPage(async () => {
    const stop = document.getElementById("stop"), status = document.getElementById("rst"),
      seen = async (isSo, what) => {
        for (const end = Date.now() + 60000; !isSo();) {
          if (Date.now() > end) throw new Error("timed out: " + what + " (status: " + status.textContent + ")");
          await new Promise((y) => setTimeout(y, 5));
        }
      },
      isScanning = () => task && task.kind === "scan" && task.state === "running" && !stop.disabled;
    decide("confirmed");
    await seen(isScanning, "frame 1 scanning");
    __refusedRequest = "DELETE /api/tasks/";
    stop.click();
    await seen(() => /refused by the test/.test(status.textContent), "stop refused");
    __refusedRequest = "";
    await seen(() => !stop.disabled, "stop enabled again");
    stop.click();
  });
  await until("[...stripTasksById.values()].every(j=>j.closed)", "stopped", 60000);
  await ev(COUNTDOWN_NEVER_ENDS + ";endCountdown()");
  await quiet();
  did["a refused stop, then a stop"] = (await actionsOf(folder)).slice(linesBeforeTheStops).filter((line) => line.topic === "scan.stop");
  await use("a stop of a task that had ended", `const was=task,stop=document.getElementById("stop");
    task=[...stripTasksById.values()].find((j)=>j.kind==="scan"&&j.closed);stop.disabled=false;stop.click();
    await new Promise((y)=>setTimeout(y,500));task=was;stop.disabled=true`);
  await ev("__answers.frameAdd={n:[3]};__refusedOps.jobJson=1");
  await use("a drawn frame that cannot be read", async () => {
    const last = await ev("frames[frames.length-1]"), beside = Math.round(last.x + last.w + 12);
    await dragLive(beside, Math.round(last.y + last.h + 8), beside + 150, Math.round(last.y + last.h + 78));
  });
  await ev("delete __answers.frameAdd;ft('framesSet',openScan.job).then(framesReadAfterAnEdit)");

  await quiet();
  await keepAScanOfPreview1(decodeURIComponent(folder));
  await ev('location.hash=""');
  await until('!document.getElementById("scan").disabled&&!location.hash.slice(1)', "landing again", 30000);
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")&&decodeURIComponent(location.hash.slice(3))!==' + JSON.stringify(decodeURIComponent(folder)), "the second scan", 60000);
  out.secondFolder = await ev("decodeURIComponent(location.hash.slice(3))");
  await until("openScanId===cur&&cur.startsWith(" + JSON.stringify(out.secondFolder) + ")&&!!openScan.detected&&frames.length>0&&!pvOpen()&&scanHasPageJob",
              "the second preview", 90000);
  await quiet();
  const openScanFolder = async (name, frameCount) => {
    await ev('location.hash="s="+encodeURIComponent(' + JSON.stringify(name) + ")");
    await until("stripWhoseReviewHandlesItsQueue===cur&&openScanId.startsWith(" + JSON.stringify(name) + ")&&frames.length>" + frameCount, "opened " + name, 60000);
  };
  await openScanFolder(decodeURIComponent(folder), 0);
  await holdQueueHead(out);
  await ev("countdownMs=300");
  await queueFrame1();
  await ev(COUNTDOWN_NEVER_ENDS);
  out.takenBackTask = await ev("jobOf(1).id");
  await use("a take back left while it is sent", async () => {
    await inPage(() => {
      __holdOps();
      window.__isRequestHeld = false;
      __heldRequest = "DELETE /api/tasks/";
      decide("skipped");
    });
    await until("window.__isRequestHeld", "the task taken back");
    await openScanFolder(out.secondFolder, 0);
    await ev("__releaseOps()");
  });
  await releaseQueueHead(out);
  await openScanFolder(decodeURIComponent(folder), 0);
  await pick(1);
  await quiet();
  await use("a decision waiting while its scan is reopened", async () => {
    await inPage(() => {
      __holdOps();
      decisionQueue = decisionQueue.then(() => __held.over);
      decide(dec[1] === "skipped" ? "pending" : "skipped");
    });
    await openScanFolder(out.secondFolder, 0);
    await openScanFolder(decodeURIComponent(folder), 0);
    await pick(1);
    await ev("__releaseOps()");
  });
  await pick(1);
  await quiet();
  const firstBefore = (await actionsOf(folder)).length,
    secondBefore = (await actionsOf(out.secondFolder)).length;
  out.stateAtTheLeave = await ev("({name:nm[1]||'',film:film.emulsion,dec:dec[1]||'pending',cmyd:kOf(1)})");
  await inPage((filmId) => {
    __holdOps("frameBox", "printEmulsion", "setName", "clicks");
    const f = frame(1);
    decisionQueue = decisionQueue.then(() => __held.over);
    decide("skipped");
    crop(f, { x: f.x, y: f.y, w: f.w - 15, h: f.h }, "right");
    click(2, 1);
    setFilm("printEmulsion", filmId);
    document.getElementById("name").value = "left";
    setName();
  }, filmB);
  await sleep(500);
  await openScanFolder(out.secondFolder, 0);
  await ev("__releaseOps()");
  await quiet();
  out.leftBehind = (await actionsOf(folder)).slice(firstBefore);
  out.inTheSecond = (await actionsOf(out.secondFolder)).slice(secondBefore);
  out.lines = await linesOf(folder);
}

async function scanlogsliders(out) {
  await previewEnd();
  await ev(COUNTDOWN_NEVER_ENDS);
  await scanLogTab([]);
  await inPage(REFUSE_AND_HOLD_WHAT_THE_TEST_NAMES);
  await ev(HOLD_A_SLIDER);
  await quiet();
  const folder = await ev("decodeURIComponent(location.hash.slice(3))"),
    did = (out.did = {}),
    actions = () => inPage(async (name) => {
      await scanLogFlushAll();
      return (await __log.lines(name)).filter((line) => line.by);
    }, folder),
    use = async (name, run) => {
      const before = (await actions()).length;
      await (typeof run === "string" ? ev("(async()=>{" + run + "})()") : run());
      await quiet(300);
      did[name] = { lines: (await actions()).slice(before), values: await ev("[1,2].map((n)=>({colour:kOf(n),tone:toneOf(n)}))") };
    },
    settled = 'await new Promise((y)=>setTimeout(y,300));',
    focusThenPress = async (name, times) => {
      await ev(`document.querySelector('#keys input[aria-label="${name}"]').focus()`);
      for (let i = 0; i < times; i++) await pressRealKey("ArrowRight");
      await ev("document.activeElement.blur()");
    };
  await pick(1);
  await use("reset of a frame at 0", "reset()");
  await use("a colour drag", () => dragSlider("keys", "Cyan", 0.5, 0.75));
  await use("a tone drag", () => dragSlider("keys", "Shadows", 0.5, 1));
  await use("a double-click", () => doubleClickSlider("keys", "Shadows", 0.99));
  await use("a drag back to where it began", () => dragSlider("keys", "Highlights", 0.5, 0.8, 0.5));
  await use("two key presses on a slider", () => focusThenPress("Whites", 2));
  await use("a cancelled drag", 'const s=__slider("keys","Blacks");s.down();s.to(5,9);s.cancel()');
  await use("a colour key during a drag", `const s=__slider("keys","Magenta");s.down();s.to(3,5);
    asActor("key",()=>act("m+"));s.to(8,9);s.up()`);
  await use("another frame during a drag", `const s=__slider("keys","Blacks");s.down();s.to(20,30);await pick(2);s.to(4,7);s.up()`);
  await pick(1);
  await use("a refused drag", '__refusedOps.tone=1;const s=__slider("keys","Blacks");s.down();s.to(44);s.up()');
  await use("a drag whose last step is refused", `const s=__slider("keys","Blacks");s.down();s.to(50,60);${settled}
    __refusedOps.tone=1;s.to(70);s.up()`);
  await use("a drag with a refused step on the way", `const s=__slider("keys","Blacks");s.down();s.to(61);${settled}
    __refusedOps.tone=1;s.to(62);${settled}s.to(63);s.up()`);
  await use("a drag while the print is read", `__holdOps("printState");const read=printSync(),s=__slider("keys","Cyan");
    s.down();s.to(1,2,12);s.up();const t=__slider("keys","Whites");t.down();t.to(1,-3);t.up();__releaseOps();await read`);
  await use("a reset of both", "reset()");
  await ev("printSet(TONE,[1,2,3,4])");
  await quiet(300);
  await use("a reset of the tone alone", "reset()");
  const dragOnWhileThePrintIsRead = `__holdOps("printState");const read=printSync();s.to(3,4);`;
  await use("a drag begun while the print is read", `const s=__slider("keys","Blacks");s.down();${dragOnWhileThePrintIsRead}
    __releaseOps();await read;s.to(5,6);s.up()`);
  await use("a drag ended while the print is read", `const s=__slider("keys","Blacks");s.down();s.to(7,8);${settled}
    ${dragOnWhileThePrintIsRead}s.up();__releaseOps();await read`);
  await use("the tab hidden during a drag", `const s=__slider("keys","Blacks");s.down();s.to(9,10);${settled}
    Object.defineProperty(document,"visibilityState",{configurable:true,value:"hidden"});
    document.dispatchEvent(new Event("visibilitychange"));delete document.visibilityState`);
  const other = (id) => ev(`[...document.getElementById("${id}").options].map((o)=>o.value).find((v)=>v&&v!==document.getElementById("${id}").value)`);
  for (const [name, op, id] of [["a paper chosen during a drag", "printPaper", await other("ppaper")],
                                ["a film chosen during a drag", "printEmulsion", await other("pfilm")]])
    await use(name, `const s=__slider("keys","Blacks");s.down();s.to(toneOf(1)[0]+1,toneOf(1)[0]+5);${settled}await setFilm("${op}","${id}")`);
  await use("a page hidden during a drag", 'const s=__slider("keys","Density");s.down();s.to(2,6);dispatchEvent(new PageTransitionEvent("pagehide"))');
  await use("the scan left during a drag", async () => {
    await ev('window.__s=__slider("keys","Yellow");__s.down();__s.to(2,4);location.hash="#lib"');
    await until('getComputedStyle(document.getElementById("rv")).display==="none"', "the review left", 20000);
  });
}

const JOB_ROWS = `[...document.querySelectorAll("#jobs tr")].slice(1).map((r)=>{const b=r.cells[2].querySelector("button");
  return {frame:+r.cells[0].textContent,state:r.cells[2].querySelector(".tag").textContent,button:b?b.textContent:"",off:!!b&&b.disabled,title:b?b.title:""}})`;
const jobRow = async (n) => (await ev(afterQueueTableSync(JOB_ROWS))).find((r) => r.frame === n);
const ROW_IS = (n, state, button) => `${JOB_ROWS}.some((r)=>r.frame===${n}&&r.state===${JSON.stringify(state)}&&r.button===${JSON.stringify(button)})`;
const pressInRow = (n) => ev(`[...document.querySelectorAll("#jobs tr")].find((r)=>r.cells[0].textContent==="${n}").querySelector("button").click()`);
const AGAIN_OFFERED = SHOWN("again") + '&&!document.getElementById("again").disabled';
const againNow = async () => ({ ...(await ev(BUTTON("again"))), shown: await ev(SHOWN("again")) });
const pressAgainUntilPreviewed = async () => {
  await until(AGAIN_OFFERED, "Retry preview offered", 30000);
  const last = await ev('Math.max(0,...lastQ.tasks.filter((t)=>t.kind==="preview").map((t)=>t.id))');
  await click("again");
  await until('lastQ.tasks.some((t)=>t.kind==="preview"&&t.id>' + last + ")", "previewed again", 30000);
};
async function clearedFrames(out, numbers) {
  await holdQueueHead(out);
  for (const n of numbers) {
    await confirmFrame(n);
    await until(`jobOf(${n})&&jobOf(${n}).state==="queued"`, n + " queued", 20000);
  }
  await until(SHOWN("clr"), "clear queue shown", 20000);
  await click("clr");
  for (const n of numbers) await until(ROW_IS(n, "retry", "Retry"), n + " to retry", 20000);
}
async function retryframes(out) {
  await previewEnd();
  await ev("countdownMs=200");
  await pick(5);
  await key("x");
  await until(ROW_IS(5, "skipped", ""), "5 skipped");
  out.allBefore = await ev(SHOWN("retryall"));
  await clearedFrames(out, [1]);
  out.allWithOne = await ev(SHOWN("retryall"));
  await releaseQueueHead(out);
  await clearedFrames(out, [2, 3]);
  await pick(6);
  out.rows = await ev(JOB_ROWS);
  out.all = { ...(await ev(BUTTON("retryall"))), shown: await ev(SHOWN("retryall")) };
  await ev(COUNTDOWN_NEVER_ENDS + ";tasksPosted.length=0");

  await pressInRow(2);
  await until("!!cancelCountdown", "the countdown of one");
  out.pressed = { row: await jobRow(2), todo: await ev(afterQueueTableSync("queueTable.todo")), sel: await ev("sel"),
                  toast: await ev('document.getElementById("tt").textContent') };
  await click("tc");
  await until(ROW_IS(2, "retry", "Retry"), "2 to retry again");
  await confirmFrame(4);
  await until("!!cancelCountdown", "the countdown of 4");
  out.confirmedAfterTheCancel = await ev(afterQueueTableSync("queueTable.todo"));
  await click("tc");
  await pick(4);
  await key("Backspace");
  await until(ROW_IS(4, "pending", ""), "4 pending again");

  await ev("window.__countdowns=0;const clock=clockAfter;clockAfter=(ms,f)=>{if(ms===countdownMs)__countdowns++;return clock(ms,f)};countdownMs=1234;0");
  await click("retryall");
  await until("[1,2,3].every((n)=>jobOf(n)&&jobOf(n).state==='queued')", "all three queued", 30000);
  out.countdowns = await ev("__countdowns");
  out.posted = await ev("tasksPosted.flatMap((t)=>t.frames).sort()");
  await releaseQueueHead(out);
  await until("[1,2,3].every((n)=>framesWithDngInLibrary.includes(n))&&" + NOTHING_OPEN, "all three scanned", 180000);
  await ev(WR_IDLE);
  await quiet();
  out.scannedRows = await ev(afterQueueTableSync(JOB_ROWS));
  out.decisions = (await scanNow()).frames.map((f) => [f.n, f.decision, !!f.raw]);
}
async function retryfailed(out) {
  await previewEnd();
  await ev(SHORT_DATA_STREAM_RETRIES);
  await seedOffset(0);
  await ev("countdownMs=200");
  await confirmFrame(1);
  await until(ROW_IS(1, "retry", "Retry") + "&&" + NOTHING_OPEN, "frame 1 failed", 120000);
  await ev(WR_IDLE);
  await quiet();
  out.failed = !!(await scanNow()).frames.find((f) => f.n === 1).failed;
  out.again = await againNow();
  await ev("RETRY.waitsMs=undefined;tasksPosted.length=0");
  await pressInRow(1);
  await until("jobOf(1)", "frame 1 queued again", 20000);
  out.posted = await ev("tasksPosted.map((t)=>t.frames)");
}
async function rescanframe(out) {
  await previewEnd();
  await ev("countdownMs=200");
  await confirmFrame(2);
  await until("framesWithDngInLibrary.includes(2)&&" + NOTHING_OPEN, "frame 2 scanned", 120000);
  await ev(WR_IDLE);
  await quiet();
  const files = () => ev(SHA_OF_FOLDER_FILES(out.folder)),
    recorded = async () => (await scanNow()).frames.find((f) => f.n === 2);
  out.first = { row: await jobRow(2), files: await files(), record: await recorded() };

  await ev(COUNTDOWN_NEVER_ENDS + ";tasksPosted.length=0");
  await pressInRow(2);
  await until("!!cancelCountdown", "the countdown");
  out.pressed = await jobRow(2);
  await click("tc");
  await until(ROW_IS(2, "done", "Rescan"), "2 done again");
  await confirmFrame(3);
  await until("!!cancelCountdown", "the countdown of 3");
  out.confirmedAfterTheCancel = await ev(afterQueueTableSync("queueTable.todo"));
  await click("tc");
  await pick(3);
  await key("Backspace");
  await until(ROW_IS(3, "pending", ""), "3 pending again");

  await ev("countdownMs=200");
  await pressInRow(2);
  await until('task&&task.kind==="scan"&&task.state==="running"&&' + STOP_ENABLED, "the rescan runs", 60000);
  await click("stop");
  await until(ROW_IS(2, "retry", "Retry") + "&&" + NOTHING_OPEN, "the stopped rescan to retry", 60000);
  await ev(WR_IDLE);
  await quiet();
  out.stopped = { files: await files(), record: await recorded() };
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED + "&&stripWhoseReviewHandlesItsQueue===cur", "reloaded", 90000);
  await until(ROW_IS(2, "done", "Rescan"), "done after a reload");
  await quiet();
  out.afterAReload = { row: await jobRow(2), started: await ev("!!cancelCountdown") };

  await ev("countdownMs=200");
  await pressInRow(2);
  await until("jobOf(2)", "queued again", 30000);
  await until("!rescan.size&&" + NOTHING_OPEN, "the rescan saved", 120000);
  await ev(WR_IDLE);
  await quiet();
  out.rescanned = { row: await jobRow(2), files: await files(), record: await recorded() };
}
async function reloadmidrescan(out) {
  await previewEnd();
  releaseGatedStream();
  await ev("countdownMs=200");
  await confirmFrame(2);
  await until("framesWithDngInLibrary.includes(2)&&" + NOTHING_OPEN, "frame 2 scanned", 120000);
  await ev(WR_IDLE);
  await quiet();
  const files = () => ev(SHA_OF_FOLDER_FILES(out.folder)),
    recorded = async () => (await scanNow()).frames.find((f) => f.n === 2);
  out.before = { files: await files(), raw: (await recorded()).raw.file };
  await pressInRow(2);
  await until('task&&task.kind==="scan"&&task.state==="running"', "the rescan runs", 60000);
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED + "&&stripWhoseReviewHandlesItsQueue===cur", "reloaded", 90000);
  await until(NOTHING_OPEN + '&&lastQ.tasks.every((t)=>ended(t.state))', "the scan server is done", 120000);
  await ev(WR_IDLE);
  await quiet();
  out.after = { files: await files(), raw: (await recorded()).raw.file, row: await jobRow(2) };
}
async function previewretry(out) {
  out.running = await againNow();
  releaseGatedStream();
  await previewEnd();
  await until(AGAIN_OFFERED, "Retry preview offered", 30000);
  out.good = await againNow();
  await pick(2);
  await dragSelectedRightEdgeLeft(40);
  await quiet();
  const kept = await ev("frameBox(frame(2))");
  await pressAgainUntilPreviewed();
  out.repeating = await againNow();
  await previewEnd();
  await until(AGAIN_OFFERED, "Retry preview offered once more", 30000);
  await quiet();
  out.border = { kept, now: await ev("frameBox(frame(2))") };
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED, "reloaded", 90000);
  await until(AGAIN_OFFERED, "offered after a reload", 30000);

  await ev(COUNTDOWN_NEVER_ENDS);
  await confirmFrame(1);
  await until("!!cancelCountdown", "the countdown");
  out.confirmed = await againNow();
  await click("tc");
  await quiet();
  out.cancelled = await againNow();
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED + "&&stripWhoseReviewHandlesItsQueue===cur", "reloaded again", 90000);
  await quiet();
  await ev(COUNTDOWN_NEVER_ENDS + ";endCountdown()");
  out.confirmedThenReloaded = await againNow();
  await pick(1);
  await key("Backspace");
  await until(AGAIN_OFFERED, "back once the only Confirm is taken back", 30000);
  await ev("countdownMs=200");
  await clearedFrames(out, [1]);
  await releaseQueueHead(out);
  await quiet();
  out.cleared = await againNow();
}
async function previewretrystopped(out) {
  await until(STOP_ENABLED, "stop offered", 30000);
  await click("stop");
  releaseGatedStream();
  await until("!pvOpen()", "stopped", 60000);
  await until(AGAIN_OFFERED, "offered after a stop", 60000);
  out.stopped = await againNow();
  await pressAgainUntilPreviewed();
  await previewEnd();
  out.frames = await ev("frames.length");
}
const greyedNow = async () => ({ again: await againNow(), rows: (await ev(JOB_ROWS)).filter((r) => r.button), all: await ev(BUTTON("retryall")) });
async function retrygreyed(out) {
  await previewEnd();
  await until(AGAIN_OFFERED, "Retry preview offered", 30000);
  await inPage(() => {
    window.__real = lastQ;
    window.__listIs = (tasks) => { lastQ = { ...__real, tasks }; addButtonShow(); };
  });
  const elsewhere = { id: 99999, strip: "elsewhere.preview1", kind: "preview", state: "done", frames: [] },
    listIs = (tasks) => inPage((tasks) => __listIs(tasks), tasks);
  await listIs([elsewhere]);
  out.unconfirmedOtherStrip = await againNow();
  await listIs([]);
  out.unconfirmedNoPreview = await againNow();
  await ev("waitForTheTaskList={};addButtonShow()");
  out.unconfirmedUnread = await againNow();
  await ev("waitForTheTaskList=null;lastQ=__real;addButtonShow()");
  await ev("countdownMs=200");
  await clearedFrames(out, [1, 2]);
  await releaseQueueHead(out);
  await quiet();
  await ev("__real=lastQ");
  out.usable = await greyedNow();
  await listIs([...(await ev("lastQ.tasks")), elsewhere]);
  out.otherStrip = await greyedNow();
  await ev("tasksPosted.length=0");
  await ev('scanFramesAgain([1],"retry")');
  await quiet();
  out.pressedWhileGreyed = { posted: await ev("tasksPosted.length"), said: await rst(), row: await jobRow(1) };
  await listIs([]);
  out.restartedServer = await greyedNow();
  await ev("waitForTheTaskList={};lastQ=__real;addButtonShow()");
  out.unread = await greyedNow();
  await ev("waitForTheTaskList=null;window.__token=sessionToken;sessionToken='';addButtonShow()");
  out.noControl = await greyedNow();
  await ev("sessionToken=__token;addButtonShow()");
  await cdp("Emulation.setDeviceMetricsOverride", { width: 390, height: 844, deviceScaleFactor: 1, mobile: false }, R().sid);
  await until("document.documentElement.scrollWidth<=innerWidth", "the strip and the print redrawn as wide as the phone", 20000);
  out.phone = await inPage(() => [...document.querySelectorAll("#jobs button"), document.getElementById("retryall")].map((b) => {
    const { left, right, height } = b.getBoundingClientRect();
    return { isInside: left >= 0 && right <= innerWidth, height, isShown: b.checkVisibility() };
  }));
}

const SINGLE_PASS_TASKS = `[...stripTasksById.values()].filter(j=>j.kind==="scan").sort((a,b)=>a.id-b.id)
  .map(j=>({id:j.id,name:j.name,frames:j.frames,state:j.state,body:j.body,found:j.found||null}))`;
const singlePassTick = () => inPage(() => {
  const tick = document.getElementById("single-pass");
  return { pressed: tick.getAttribute("aria-pressed"),
    section: [...tick.closest("section").children].map((e) => [e.tagName, e.textContent]),
    title: tick.title,
    isInSettings: !!tick.closest("#settings"), stored: localStorage.getItem("singlePassScanning") };
});
const pressSpaceOnTheSinglePassTick = async () => {
  await ev('location.hash="#settings"');
  await until('document.getElementById("single-pass").checkVisibility()', "the setup page");
  await ev('document.getElementById("single-pass").focus()');
  for (const type of ["keyDown", "keyUp"])
    await cdp("Input.dispatchKeyEvent", { type, key: " ", code: "Space", text: type === "keyDown" ? " " : "",
      windowsVirtualKeyCode: 32 }, R().sid);
};
async function tickedThenPreviewed(out) {
  await landAndPick(out);
  out.tickAtFirst = await singlePassTick();
  await pressSpaceOnTheSinglePassTick();
  out.tickPressed = await singlePassTick();
  await scan(out);
  out.tickAfterTheReload = await singlePassTick();
  await previewEnd();
  await ev("keepSpoolsForTests=1");
  await ev(COUNTDOWN_NEVER_ENDS);
}
async function confirmOnly(...numbers) {
  for (const n of [1, 2, 3, 4, 5, 6]) {
    await pick(n);
    await key(numbers.includes(n) ? "Enter" : "x");
    await until(decIs(n, numbers.includes(n) ? "confirmed" : "skipped"), n + " decided");
  }
}
const LANDED = (...numbers) => JSON.stringify(numbers) +
  ".every(n=>framesWithDngInLibrary.includes(n))&&[...stripTasksById.values()].every(j=>j.closed)";
async function saveSinglePassSpools(out) {
  out.tasks = await ev(SINGLE_PASS_TASKS);
  for (const t of out.tasks) out["win" + t.frames[0]] = await opfsSave(out.strip, t.name, "win" + t.frames[0]);
}
async function singlepass(out) {
  await tickedThenPreviewed(out);
  await confirmOnly(1, 2, 3);
  await ev(`(()=>{const real=singlePassTaskSent;window.tasksOpenAtEachPost=[];singlePassTaskSent=(id,body)=>{
    tasksOpenAtEachPost.push([...stripTasksById.values()].filter(j=>j.kind==="scan"&&!j.closed&&!j.isFilmShiftKnown).length);
    if(tasksOpenAtEachPost.length===2)document.getElementById("single-pass").click();
    return real(id,body)}})()`);
  await ev("countdownMs=300;maybeStart()");
  await until(LANDED(1, 2, 3), "three frames landed", 240000);
  await ev(WR_IDLE);
  await saveSinglePassSpools(out);
  out.tasksPosted = await ev('tasksPosted.filter(t=>t.kind==="scan")');
  out.tasksOpenAtEachPost = await ev("tasksOpenAtEachPost");
  out.tickAtTheEnd = await singlePassTick();
}
async function singlepassreload(out) {
  await tickedThenPreviewed(out);
  await confirmOnly(1, 2);
  await ev("queueTheNextFrame=async()=>{}");
  await ev("countdownMs=300;maybeStart()");
  await until("jobOf(1)", "frame 1 queued", 20000);
  await ev(COUNTDOWN_NEVER_ENDS);
  await until(LANDED(1), "frame 1 landed", 120000);
  await ev(WR_IDLE);
  await saveSinglePassSpools(out);
  const { win1 } = out;
  await ev('stripFocusPut("film_shift_mm = 0.500\\n");scanSave()');
  out.framesQueuedBeforeTheReload = await ev('tasksPosted.filter(t=>t.kind==="scan").map(t=>t.frames[0])');
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED + "&&stripWhoseReviewHandlesItsQueue===cur", "reloaded", 90000);
  await ev("keepSpoolsForTests=1");
  await ev("countdownMs=300;maybeStart()");
  await until(LANDED(1, 2), "frame 2 landed", 120000);
  await ev(WR_IDLE);
  await saveSinglePassSpools(out);
  out.win1 = win1;
  out.keysOfFrame2 = await inPage(async () => {
    const j = [...stripTasksById.values()].find((x) => x.kind === "scan" && x.frames[0] === 2),
      { head } = (await SD.whole({ strip: cur, name: j.name })).p;
    await filmShiftForget();
    return { queued: j.keys, fromItsHeader: await ft("scanKeys", [2], pxOf(2), head), focus: openScan.focus };
  });
}
async function singlepassolder(out) {
  await tickedThenPreviewed(out);
  await confirmOnly(1);
  await ev("countdownMs=300;maybeStart()");
  await until(LANDED(1), "frame 1 landed", 120000);
  await ev(WR_IDLE);
  const [first] = await ev(SINGLE_PASS_TASKS),
    keptTask = (writeTaskOrNothing) => inPage(async (writeTask) =>
      navigator.locks.request("calibration.rec", async () => {
        const root = await navigator.storage.getDirectory(),
          file = await root.getFileHandle("calibration.rec"),
          bytes = new Uint8Array(await (await file.getFile()).arrayBuffer());
        if (writeTask) {
          new Float64Array(bytes.buffer, 0, 2)[1] = writeTask;
          const out = await file.createWritable();
          await out.write(bytes);
          await out.close();
        }
        return new Float64Array(bytes.buffer, 0, 2)[1];
      }), writeTaskOrNothing);
  out.first = first.id;
  out.keptFirst = await keptTask();
  await keptTask(first.id + 5);
  const spool = await inPage(async ({ name }) => {
    const [, , boot, handle] = (await SD.list(cur)).find(([n]) => n === name),
      bytes = new Uint8Array(await (await handle.getFile()).arrayBuffer());
    let text = "";
    for (let at = 0; at < bytes.length; at += 8192) text += String.fromCharCode(...bytes.subarray(at, at + 8192));
    return { boot, base64: btoa(text) };
  }, first);
  await reload();
  await until(LOADED_WITH_A_FRAME_PICKED + "&&stripWhoseReviewHandlesItsQueue===cur", "reloaded", 90000);
  out.isReplayed = await inPage(async ({ name, id }, { boot, base64 }) => {
    const strip = await (await SD.stripsDirectory()).getDirectoryHandle(encodeURIComponent(cur), { create: true }),
      file = await strip.getFileHandle(encodeURIComponent(name) + "@" + boot + "." + id + ".rec", { create: true }),
      out = await file.createWritable();
    await out.write(Uint8Array.from(atob(base64), (c) => c.charCodeAt(0)));
    await out.close();
    const { td } = await SD.whole({ strip: cur, name, id, boot: lastQ.boot, live: 1 });
    return !!td.ok;
  }, first, spool);
  out.keptAfterTheReplay = await keptTask();
}
async function frame1AtTheGate(out, ...confirmed) {
  await tickedThenPreviewed(out);
  await confirmOnly(...confirmed);
  await ev("countdownMs=300;maybeStart()");
  await until(writing(1), "frame 1 writing", 60000);
}
const scansAndMarks = async () => ({ tasks: (await ev(SINGLE_PASS_TASKS)).map((t) => t.frames),
  states: await ev(afterQueueTableSync("[1,2,3].map(n=>stateOf(frame(n)))")),
  posted: await ev('tasksPosted.filter(t=>t.kind==="scan").map(t=>t.frames)') });
const ALL_CLOSED = "[...stripTasksById.values()].every(j=>j.closed)";
async function singlepassstop(out) {
  await frame1AtTheGate(out, 1, 2, 3);
  await until("jobOf(2)", "frame 2 queued", 60000);
  await click("stop");
  releaseGatedStream();
  await until(ALL_CLOSED, "the strip stopped", 60000);
  await sleep(3000);
  await until(ALL_CLOSED, "nothing started again", 60000);
  out.stopped = await scansAndMarks();
}
async function singlepasscancel(out) {
  await frame1AtTheGate(out, 1);
  await until("jobOf(1).isFilmShiftKnown", "the shift measured", 60000);
  await ev(COUNTDOWN_NEVER_ENDS);
  for (const n of [2, 3]) {
    await pick(n);
    await key("Enter");
    await until(decIs(n, "confirmed"), n + " confirmed");
  }
  await until('!document.getElementById("toast").hidden', "the toast");
  await ev("queueTheNextFrame(cur)");
  await ev("countdownMs=300");
  await click("tc");
  out.said = await ev('document.getElementById("rst").textContent');
  releaseGatedStream();
  await until(LANDED(1), "frame 1 landed", 120000);
  await sleep(3000);
  out.cancelled = await scansAndMarks();
  await pick(2);
  await key("Enter");
  await until(LANDED(1, 2), "frame 2 landed", 120000);
  await sleep(3000);
  out.confirmedAgain = await scansAndMarks();
}
async function singlepassfails(out) {
  await frame1AtTheGate(out, 1, 2, 3);
  await ev(COUNTDOWN_NEVER_ENDS);
  await ev('api("/api/tasks/"+jobOf(1).id,{method:"DELETE"})');
  releaseGatedStream();
  await until('jobOf(2)||!document.getElementById("toast").hidden', "the frames after it", 60000);
  await sleep(1000);
  out.failed = await scansAndMarks();
  out.toast = await ev('document.getElementById("toast").hidden?"":document.getElementById("tt").textContent');
}
async function singlepassjoined(out) {
  await tickedThenPreviewed(out);
  await confirmOnly(1);
  await ev("(()=>{const real=filmShiftMeasure;window.__measured=0;filmShiftMeasure=(...a)=>{__measured++;return real(...a)}})()");
  await ev("countdownMs=300;maybeStart()");
  await until("__measured===1&&jobOf(1).isFilmShiftKnown", "the shift measured", 60000);
  await inPage(() => {
    window.__joinedLate = Object.assign({}, jobOf(1), { isFilmShiftKnown: false });
    window.__linesBefore = jobOf(1).td.parts[0].lineCount;
    filmShiftFollow(__joinedLate, jobOf(1).td);
  });
  releaseGatedStream();
  await until(LANDED(1) + "&&__joinedLate.isFilmShiftKnown", "frame 1 landed", 120000);
  out.linesBefore = await ev("__linesBefore");
  out.measured = await ev("__measured");
}

const MODES = { determinefocus, singlepass, singlepassreload, singlepassolder, singlepassstop, singlepasscancel, singlepassfails, singlepassjoined, whiteclipped, retryframes, retryfailed, rescanframe, reloadmidrescan, previewretry, previewretrystopped, retrygreyed, scanlogagain, librarygrid, recentorder, scanlogsliders, cropleft, crophalfheld, scanlogscan, scanlogactions, scanlogcontrols, editoroverlaps, editorlog, scanlogframes, scanlogstart, scanlogdiscard, scanlogwriter, scanlogtrouble, scanlog, wideframe, landingasksnoresolution, frameresolution, dmaxoff, dmaxoffstart, holderland, oldserver, oldserverreview, oldpreview, holderrefused, again: againMode, oldscan, orient, nogpu, softgpu, motorpositions, panel, dustpv, full, replay, reopen, jobQueue, fail, viewer, live, landing, library, libviewer, mixedfolder, unreadablerecord, secondpreview, addscan, scanscreen, stopthenadd, stopthenscan, scanincountdown, stopsaving, stopended, emptypreview, stoppreview, leftunread, nextscan, strandedsave, takeoverleft, leftforanother, newerunread, takeoverlibraries, olderrecent, reloadmidscan, reloadstepheld, tasksunread, takenwhileopening, takeoversaving, idlecontrol, readonlyscan, addbuttons, addtoold, addrefused, folderfull, watchfolder, refusedstart, unanswered, twolibraries, leftpreview, noframes, passingfailure, recordsgone, unreadableheader, abandonedrun, tworuns, swappedpreview, latechunk, lateframes, mapok, mapsearch, mapnear, probeoff, edge, speed, cropheld, edits: framesMode, edits2: frames2Mode, races, folder, livestop, qsswitch, short, recover, broken, cutnext, goneunseen, gonebackoff, cropsunsaved, deletedscan, probereload, answerrefused: probefails, failsafterthechoice: probefails, failsatthestream, probestoppedunseen, windowendedunseen, probelistunread, probelistunreadnopreview: probelistunread, stepfails, leftoverwindow, sweptwhileswitching, switchedwhiledeciding: sweptwhileswitching, numberusedagain, deleteasks, deletewhilestarting, deletewhilestarted: deletewhilestarting, deletewhilesavingno: deletewhilesaving, deletewhilesavingyes: deletewhilesaving, deletewhilesavingfails: deletewhilesaving, fileerror, faultypixels, microcodelock, stuckfolder, blocksitself, sliders };
async function run(out) {
  if (!["determinefocus", "singlepass", "singlepassreload", "singlepassolder", "singlepassstop", "singlepasscancel", "singlepassfails", "singlepassjoined", "editoroverlaps", "editorlog", "scanlogframes", "scanlogstart", "scanlogdiscard", "scanlogwriter", "scanlogtrouble", "landing", "library", "libviewer", "librarygrid", "recentorder", "scanlog", "mixedfolder", "unreadablerecord", "newerunread", "addbuttons", "scanscreen", "addtoold", "folderfull", "noframes", "passingfailure", "recordsgone", "unreadableheader", "softgpu", "holderland", "landingasksnoresolution", "frameresolution", "wideframe", "dmaxoff", "dmaxoffstart", "oldserver", "oldserverreview", "oldpreview", "holderrefused", "deletedscan", "deleteasks", "microcodelock"].includes(R().mode))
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
