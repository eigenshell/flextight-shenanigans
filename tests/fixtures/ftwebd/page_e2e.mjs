// SPDX-License-Identifier: GPL-2.0-or-later
// The page end to end in a headless Chromium (DevTools protocol over
// node's WebSocket; node >= 22): a user's choices, keys and drags against
// ftwebd on its fake scanner (ftwebd_fake), through tests/test_page.py's
// proxy (the tasks' data streams passed record by record: the preview
// paced, focus crops given a known peak, holds and cuts), the prints written to the picked folder. tests/test_page.py
// checks them.
//
//   node page_e2e.mjs <chromium> <http://127.0.0.1:port/> <screenshot dir> <mode> [hold file] [dav url]
//
// Prints one JSON line. Modes:
// full: landing, SCAN, the review while the preview streams, a crop,
//   the windows posted per window (the first sweeps, the page answers it,
//   the rest carry its offset), the folder write, a rescan.
// replay: frame 1 judged while the preview streams, the page reloaded
//   (its records replayed from OPFS, the rest pulled from their count),
//   the preview's end, its OPFS file saved.
// reopen: the preview's end, the strip opened again from the landing
//   and by a reload: read from OPFS, nothing pulled again.
// missing: the preview's end, OPFS cleared, a reload: "scan data is on
//   another browser: rescan".
// batch: the queue: a sweep held and stopped; windows queued behind
//   another strip's waiting task; unconfirm (DELETE + re-post); a
//   reload; Clear; the rest landing.
// fail: the window does not come (the proxy drops it): every retry gone,
//   the page stops its task.
// viewer: a second tab (another device) watches, takes over (the first
//   tab's job ends), restarts from failed.
// live: the live bar's rows while the preview scans, Invert on and off
//   while it streams (the strip in so far), left on to its end, then off
//   and on again.
// noholder: the landing without a holder id: SCAN refused (planning is
//   blocked), no strip made.
// mapok / mapsweep / mapanyway: the map seeded for frame 1's window
//   (its holder + bucket's offset at 0, conf 3), the peek switch on,
//   frame 1 alone confirmed: the peek (3 crops around 0); in spec
//   (mapok), out of spec then "Sweep and update" (mapsweep) or "Scan
//   anyway" (mapanyway).
// mapsweep2 / mapsweepn: mapsweep with the offset at 2 steps / at -350
//   (off the sweep's 0-centred grid).
// mapedge: mapsweep whose sweep finds no peak: the window ends unscanned.
// mapnear: mapok with the offset stored at the bucket 50 above only (the
//   nearest): the check around it, its peak stored at the window's own.
// peekoff: nothing in the map, the peek switch off (every other mode
//   turns it on in scan()): frame 1's window at 0, no crops.
// edge: nothing in the map, frame 1 alone: its sweep rises to the end
//   of the reach: "focus calibration required", not scanned.
// speed: frames 1 and 2 in one window, the rest skipped; worker calls
//   counted by op while it lands and while the page is used (clicks,
//   turn, picks, the strip bar, the lanes).
// edits: the free-form edits end to end (tests/test_page.py
//   test_page_frames): a drawn frame, split and merge with both presets
//   and the buttons, undo and redo before anything is scanned, the cap,
//   a frame drawn inside a queued window's own task, the half frame's
//   JPEG, the reload and the dropped stack.
// look: the landing and the review after the preview's end at 1280 x 800
//   and 390 x 844, each screenshot into the screenshot dir (for a human
//   look), and its measures (side scroll, the rail, tap targets, the
//   beds, the state tag, reduced motion).
// arcland: the archive card: SCAN disabled until a film is set, an
//   emulsion presets it, a hand pick sticks until the next emulsion
//   change, #res hidden; SCAN makes an archive strip (strip.scan: type,
//   ppi, film, holder_id).
// archive: an archive strip end to end: the estimate with Go, one sweep
//   per missing block (focus tasks, the map PUT), one archive task per
//   frame, the detach; then the job's end and the map.
// arccancel: the estimate's Cancel posts nothing.
// quickconn: quick scan to a connection (decision 16): frame 1's pair
// relayed through Sancho in small segments to the fake DAV, a 502
// retried, a second write's _2, a retry cancelled.
// livestop: frame 1's window paced; Stop while its live JPEG is being
//   written: the folder's file aborted, none left.
// qsstall: quick scan to a connection whose segment after the header
//   fails for a while (the retry waits): the lines coming meanwhile are
//   not held for the write (the chain stays one drain), the file
//   completes after it.
// qsswitch: another strip opened while frame 1's live JPEG opens (its
//   jpegBegin held): no file left, the engine's frame 1 free again.
// arcview: archive's detach, then a second tab: the progress line, Take
//   over asks first, Stop archive, the failed frames offered again.
// arcconfirm: an archive strip whose frames are confirmed as in a quick
//   review (the countdown run out) before Go: archive tasks only, no
//   share window.
// quickkind: quick scan, frame 1 confirmed: its window is a share task.
import { spawn } from "node:child_process";
import { mkdtempSync, readFileSync, existsSync, rmSync, writeFileSync, appendFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const [chrome, url, dl, mode, hold, dav] = process.argv.slice(2);
const prof = mkdtempSync(join(tmpdir(), "ftweb-e2e-"));
const proc = spawn(chrome, ["--headless=new", "--remote-debugging-port=0",
  "--user-data-dir=" + prof, "--no-first-run", "--no-default-browser-check",
  "--disable-gpu", "--window-size=1100,900",
  // Chrome will not sandbox itself as root (CI containers run as root)
  ...(process.getuid?.() === 0 ? ["--no-sandbox"] : []), "about:blank"],
  // stderr through: the test shows it when Chrome never comes up
  { stdio: ["ignore", "ignore", "inherit"] });
const sleep = ms => new Promise(r => setTimeout(r, ms));
let ws, seq = 0;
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
    } else events.push(d);
  };
}
const cdp = (method, params = {}, sessionId) => new Promise((y, n) => {
  pending.set(++seq, [y, n]);
  ws.send(JSON.stringify({ id: seq, method, params, sessionId }));
});

// a tab: its own session (sessionStorage: its own token, as another
// device would have)
async function tab() {
  const { targetId } = await cdp("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await cdp("Target.attachToTarget", { targetId, flatten: true });
  await cdp("Runtime.enable", {}, sessionId);
  await cdp("Page.enable", {}, sessionId);
  return sessionId;
}
let sid;
async function ev(expr, s = sid) {
  const r = await cdp("Runtime.evaluate", { expression: expr, awaitPromise: true,
                                            returnByValue: true }, s);
  if (r.exceptionDetails) throw new Error(expr + ": " + JSON.stringify(r.exceptionDetails));
  return r.result.value;
}
async function until(expr, what, ms = 60000, s = sid) {
  for (let t = 0; t < ms; t += 100) {
    const v = await ev(expr, s);
    if (v) return v;
    await sleep(100);
  }
  const st = await ev('(document.getElementById("rst")||document.getElementById("st")).textContent', s);
  const log = await ev('(document.getElementById("log")||{}).textContent', s);
  const dbg = await ev('(async()=>JSON.stringify({tk:[...tk.values()].map(j=>({id:j.id,kind:j.kind,name:j.name,state:j.state,closed:j.closed,srv:j.srv,td:j.td?{st:j.td.state,why:j.td.why,retry:j.td.retry,parts:Object.keys(j.td.parts).map(k=>[k,j.td.parts[k].n,j.td.parts[k].lines,j.td.parts[k].whole])}:null})),landed,dec,q:await api("/api/tasks").catch(e=>String(e)),fz:typeof fzAt!=="undefined"?fzAt:null,sd:typeof SD!=="undefined"?"":""}))()', s).catch(e=>String(e));
  throw new Error("timed out: " + what + " (status: " + st + ")\nDBG " + dbg + "\n" + String(log).slice(-800));
}
const key = (k, s = sid) => ev('dispatchEvent(new KeyboardEvent("keydown",{key:' + JSON.stringify(k) + '}))', s);
const mouse = (type, x, y) => cdp("Input.dispatchMouseEvent", { type, x, y, button: "left",
  buttons: type === "mouseReleased" ? 0 : 1, clickCount: 1 }, sid);
// drag the selected frame's right edge left by dx css px in the large view
async function dragRight(dx) {
  const [x, y] = await ev('(()=>{const S=toScreen(frame(sel)),c=document.getElementById("big"),' +
    'r=c.getBoundingClientRect(),k=r.width/c.width;return [r.left+(S.x+S.w)*k,r.top+(S.y+S.h/2)*k]})()');
  await mouse("mousePressed", x, y);
  for (let i = 1; i <= 5; i++) await mouse("mouseMoved", x - dx * i / 5, y);
  await mouse("mouseReleased", x - dx, y);
}
// a strip file's text (the page's token), or its status when not 200
const fileText = f => '(async()=>{const r=await fetch(S(' + JSON.stringify(f) + '),{headers:H()});return r.ok?r.text():r.status})()';
const fileHas = (f, re) => fileText(f) + '.then(t=>' + re + '.test(t))';
// this browser's OPFS (stream.js: strips/<strip>/<name>@<id>.rec): a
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
  const f = join(dl, "opfs-" + key + ".rec");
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
// a page that has no connections yet: the landing and the panel's first read
async function bare() {
  await cdp("Page.navigate", { url }, sid);
  await until('document.getElementById("tg-list")', "landing and panel");
  await until('document.getElementById("tg-say").textContent', "connections read");
}
async function settings() {
  await ev('location.hash="settings"');
  await until('!document.getElementById("settings").hidden', "settings");
}
// the password: distinctive, so a leak into the page is findable
// (tests/test_page.py gives webdav_fake the same)
const PASS = "Pw-7f3k9q";
const fillTarget = (u) => ev('(()=>{document.getElementById("tg-url").value=' +
  JSON.stringify(u) + ';document.getElementById("tg-user").value="u";' +
  'document.getElementById("tg-pass").value=' + JSON.stringify(PASS) + '})()');
// where the password must never be: localStorage, the DOM (text and
// markup) and the status lines
const leaks = () => ev('(()=>{const p=' + JSON.stringify(PASS) + ',ls=[];' +
  'try{for(let i=0;i<localStorage.length;i++){const k=localStorage.key(i);ls.push(k,localStorage.getItem(k))}}catch(e){}' +
  'const say=["tg-say","st","rst"].map(i=>(document.getElementById(i)||{}).textContent||"").join("\\n");' +
  'return {pass:document.getElementById("tg-pass").value,ls:ls.join("\\n").includes(p),' +
  'dom:document.documentElement.outerHTML.includes(p)||document.body.innerText.includes(p),say:say.includes(p)}})()');
// a fake File System Access folder: records each file in __files
// ({size, text}) and __blobs (the Blob, for the byte compares). Like the
// real API, getFileHandle create:true makes the entry (0 bytes) before
// any write, a writable's writes land at its close (abort drops them),
// and removeEntry drops the entry. __calls counts each file's write
// calls; __closed[n] says, at its close, whether a quick-scan window's
// data was still coming (its task's data not ended). query/request set the words the
// handle answers (__queried/__requested count the asks), fail is a
// statement run inside write (n is the file name; __writes counts the
// writes that got through), reset starts a new folder and forgets the
// remembered handle. IndexedDB cannot clone this handle, so folderGet/
// folderPut are swapped for a slot (__stored): the remembered-folder path.
const FSA = (query = "granted", request = "granted", fail = "", reset = true) =>
  `(()=>{window.__perm=${JSON.stringify([query, request])};
  window.__fail=async(n)=>{${fail}};
  if (${reset} || !window.__dir) {
    window.__files={};window.__blobs={};window.__picked=0;window.__queried=0;
    window.__requested=0;window.__writes=0;window.__aborts=0;window.__stored=null;
    window.__calls={};window.__closed={};
    const nf = n => { const e = new Error("not found: " + n); e.name = "NotFoundError"; return e; };
    window.__dir = {
      name: "out",
      async queryPermission() { window.__queried++; return window.__perm[0]; },
      async requestPermission() { window.__requested++; return window.__perm[1]; },
      async getFileHandle(n, o) {
        if (!(n in window.__files)) {
          if (!(o && o.create)) throw nf(n);
          window.__files[n] = { size: 0, text: "" };
        }
        return {
          async createWritable() {
            const parts = [];
            return {
              async write(b) {
                await window.__fail(n);
                window.__writes++;
                window.__calls[n] = (window.__calls[n] || 0) + 1;
                parts.push(b instanceof Blob ? b : new Blob([b]));
              },
              async close() {
                const b = new Blob(parts);
                const text = /\\.txt$/.test(n) ? await b.text() : "";
                window.__files[n] = { size: b.size, text };
                window.__blobs[n] = b;
                window.__closed[n] = [...tk.values()].some(j => j.kind === "share" && j.td && j.td.state === "open");
              },
              async abort() { window.__aborts++; },
            };
          },
        };
      },
      async removeEntry(n) {
        if (!(n in window.__files)) throw nf(n);
        delete window.__files[n];
        delete window.__blobs[n];
      },
    };
  }
  Object.defineProperty(window, "showDirectoryPicker", {
    value: async () => { window.__picked++; return window.__dir; },
    writable: true, configurable: true,
  });
  folderGet = async () => window.__stored;
  folderPut = async (h) => (window.__stored = h);
})()`;
const fileB64 = (n) => ev('(async()=>{const b=window.__blobs[' + JSON.stringify(n) + '];if(!b)return null;const u=new Uint8Array(await b.arrayBuffer());let s="";for(let i=0;i<u.length;i+=8192)s+=String.fromCharCode.apply(null,u.subarray(i,i+8192));return btoa(s)})()');
// worker calls by op (and op:frame), sends and replies in order, and
// streamFeed buffers moved by a transfer: counted in the page (each
// worker's postMessage wrapped, its transfer list passed on)
const COUNT = `window.__ops||(()=>{window.__ops={};window.__seq=[];const op={};
for(const w of [W,typeof WS==="object"?WS:null].filter(Boolean)){
const p=w.postMessage.bind(w),o=w.onmessage;
w.postMessage=(m,t)=>{op[m.id]=m.op;const c=k=>__ops[k]=(__ops[k]||0)+1;c(m.op);
if(m.a&&typeof m.a[0]==="number")c(m.op+":"+m.a[0]);__seq.push(">"+m.op);p(m,t||[]);
if(m.op==="streamFeed"){c("feeds");if(m.a[0].byteLength===0)c("detached")}};
w.onmessage=e=>{__seq.push("<"+op[e.data.id]);o(e)}}})()`;
const OPS0 = '(Object.keys(__ops).forEach(k=>delete __ops[k]),__seq.length=0)';
const OPS = '({...__ops})';
// nothing in flight: no worker call, no render, no prefetch
const IDLE = 'calls.size===0&&!(typeof render==="object"&&render.busy)' +
  '&&!(typeof pre==="object"&&(preBusy||pre.length))';

// the landing page, SCAN, the review: the live bar and frame 1 while the
// preview streams (the proxy paces its raw)
async function scan(out) {
  await cdp("Page.navigate", { url }, sid);
  await until('document.querySelectorAll("#res .res").length === 6 && document.getElementById("em").options.length > 0', "landing");
  // headless Chromium exposes showDirectoryPicker but no picker: every
  // share write goes to the fake folder; tests/test_page.py reads it
  await ev(FSA("granted", "granted"));
  // no default output: the quick row's folder is chosen before SCAN
  await until('!!document.getElementById("oq-choose")', "output rows");
  await ev('document.getElementById("oq-choose").click()');
  await until('sessionStorage.getItem("oq")==="folder" && !document.getElementById("scan").disabled', "quick output chosen");
  out.res = await ev('[...document.querySelectorAll("#res .res")].map(b=>b.textContent)');
  out.holder = await ev('document.getElementById("holder").selectedOptions[0].textContent');
  out.recent = await ev('document.getElementById("recent").textContent');
  out.token = await ev("tok");
  await ev('document.querySelector("#res .res[data-ppi=\\"1220\\"]").click()');
  // the holder loaded (the focus map's key), remembered per browser
  await ev('(()=>{const h=document.getElementById("hid");h.value="24x217-a";h.dispatchEvent(new Event("change"))})()');
  // the peek switch on (the modes that sweep a holder never measured);
  // peekoff leaves it off (the default)
  if (mode !== "peekoff") await ev('ls("peek","1");document.getElementById("peek").checked=true');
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
  // the scan waits for the last decision (the countdown restarts on each)
  await ev("startMs=1e9");
  out.scanFile = await ev(fileText("strip.scan"));
  // frame 1 (qwerty): C + C + M - (w w d), turn right (g), confirm (Enter)
  for (const k of ["w", "w", "d"]) await key(k);
  await until('[...document.querySelectorAll("#keys b")].map(b=>b.textContent).join() === "+2,-1,0,0"', "clicks");
  await key("g");
  await until(fileHas("strip.print", '/\\[frame 1\\]\\ncmyd = 2 -1 0 0\\nrotate = 90\\n/'), "frame 1 saved");
  await key("Enter");
  await until(fileHas("strip.review", '/^1 confirmed$/m'), "frame 1 confirmed");
  out.confirmedMid = await ev("!!pvOpen()");
  await until("sel === 2", "next frame");
  // frame 2 (dvorak): turn right (i), D + (') and a name, confirm
  await ev('localStorage.setItem("keys","dvorak")');
  await key("i");
  await key("'");
  await until('[...document.querySelectorAll("#keys b")].map(b=>b.textContent).join() === "0,0,0,+1"', "dvorak D+");
  await ev('(()=>{const n=document.getElementById("name");n.value="dog";n.dispatchEvent(new Event("change"))})()');
  await until(fileHas("strip.print", '/\\[frame 2\\]\\nname = dog\\ncmyd = 0 0 0 1\\nrotate = 90\\n/'), "frame 2 saved");
  await key("Enter");
  await until("sel === 3", "frame 3");
  // the preview's end: every frame, frame 1 as shown (locked), strip.job
  // the page's own, strip.preview.job the stream's frames (the page's PUT)
  await previewEnd();
  out.f1End = await ev("JSON.stringify(frame(1))");
  out.state1 = await ev("stateOf(frame(1))");
  out.labelsEnd = await labels();
  out.statesEnd = await ev('frames.map(f=>stateOf(f))');
  out.noThumbs = await ev('!document.getElementById("thumbs") && !document.querySelector(".th")');
  out.previewJob = await ev(fileText("strip.preview.job"));
  // frame 3: a crop (its right edge dragged in), kept as the job's window
  await ev("pick(3)");
  out.before = await ev(fileText("strip.job"));
  await dragRight(40);
  await until(fileText("strip.job") + '.then(t=>t!==' + JSON.stringify(out.before) + ')', "crop kept");
  out.after = await ev(fileText("strip.job"));
  await key("Enter");
  await until("sel === 4", "frame 4");
  // frame 6 (half) is an ordinary frame: confirmed, queued after 5 at the
  // strip's ppi, its JPEG px x own/36 on its long side
  await pick(6);
  out.halfBefore = (await badges([6]))[0];
  await key("Enter");
  await until(fileHas("strip.review", '/^6 confirmed$/m'), "6 confirmed");
  out.halfState = (await badges([6]))[0];
  // 4 skipped (x), 5 confirmed: none pending, the scan starts
  await pick(4);
  await key("x");
  await until("sel === 5", "frame 5");
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent+" |band "+(fzAt&&fzAt[2]))).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})');
  await ev("window.plotted=0;{const p0=plot;plot=()=>{plotted=!document.getElementById(\"fz\").hidden||1;p0()}}");
  await ev("startMs=3000");
  await key("Enter");
  await until('!document.getElementById("toast").hidden || [...tk.values()].some(j=>j.kind==="share")', "starting toast");
  // window {1, 2} sweeps (nothing saved): the page answers it; window
  // {3} waits for that answer, then carries its offset
  await until('[...tk.values()].filter(j=>j.kind==="share").length === 2 && landed.includes(1) && landed.includes(5) && [...tk.values()].every(j=>j.closed)', "windows landed", 120000);
  await ev("landQ");
  out.tasks = await ev('[...tk.values()].filter(j=>j.kind==="share").sort((a,b)=>a.id-b.id).map(j=>({id:j.id,name:j.name,body:j.body,keys:j.keys,state:j.state}))');
  out.review = await ev(fileText("strip.review"));
  out.job = await ev(fileText("strip.job"));
  out.focusFile = await ev(fileText("strip.focus"));
  out.map = await ev('get("/api/focusmap")');
  out.fadv = await ev('document.getElementById("fadv").textContent');
  out.ledger = await ev('get("/api/ledger")');
  out.landed1 = await ev("landed.slice()");
  out.states = await ev('frames.map(f=>stateOf(f))');
  out.labelsLanded = await labels();
  out.plot = await ev("!!plotted");
  // the live JPEGs of both windows (several frames open at once)
  await until('(document.getElementById("qsw").textContent.match(/wrote /g)||[]).length === 5', "live written", 60000).catch(() => {});
  out.live = { said: await ev('document.getElementById("qsw").textContent'),
               err: await ev('document.getElementById("qsw").classList.contains("err")'),
               files: await ev("Object.keys(window.__files).sort()") };
  // the write: frame 1 into the fake output folder (tests/test_page.py
  // reads the pair); there is no zip. The live JPEG took the name while
  // the window scanned (decision 17): the Write's full pipeline is _2
  await pick(1);
  await until('!document.getElementById("dl").disabled', "write ready");
  await ev('document.getElementById("dl").click()');
  const f1 = out.strip + "_frame01_2";
  await until('!!window.__blobs[' + JSON.stringify(f1 + ".jpg") + '] && !!window.__blobs[' + JSON.stringify(f1 + ".jpg.txt") + ']', "written", 30000);
  out.jpeg1 = await fileB64(f1 + ".jpg");
  out.txt1 = await ev('window.__files[' + JSON.stringify(f1 + ".jpg.txt") + '].text');
  // a crop on a scanned frame asks; R: a rescan of that frame alone, its
  // own window (another name)
  await dragRight(20);
  await until('document.getElementById("dlg").open', "rescan dialog");
  out.question = await ev('document.getElementById("dq").textContent');
  await cdp("Input.dispatchKeyEvent", { type: "keyDown", key: "r", text: "r" }, sid);
  await until('[...tk.values()].filter(j=>j.kind==="share").length === 3', "rescan posted", 30000);
  await until('[...tk.values()].every(j=>j.closed) && !rescan.size', "rescan landed", 90000);
  await ev("landQ");
  out.keymapText = await ev('(()=>{keymap();const t=document.getElementById("km").textContent;keymap();return t})()');
  await sleep(300);
  out.rescanTask = await ev('[...tk.values()].filter(j=>j.kind==="share").sort((a,b)=>b.id-a.id).map(j=>({name:j.name,frames:j.frames,focus:j.body.focus}))[0]');
  out.landed = await ev("landed.slice()");
  out.seen = await ev("stSeen");
  out.print = await ev(fileText("strip.print"));
  // the scan data as this browser keeps it (the box keeps none)
  out.opfs = (await ev(opfsLs(out.strip))).map(f => f.name);
  out.win1 = await opfsSave(out.strip, out.tasks[0].name, "win1");
}

async function replay(out) {
  await ev("startMs=1e9");
  await key("w");
  await until(fileHas("strip.print", '/\\[frame 1\\]\\ncmyd = 1 0 0 0\\n/'), "frame 1 clicked");
  await key("Enter");
  await until(fileHas("strip.review", '/^1 confirmed$/m'), "frame 1 confirmed");
  out.confirmedMid = await ev("!!pvOpen()");
  out.pvJobMid = await ev(fileText("strip.preview.job"));
  // a reload while the preview still comes: its records so far replayed
  // from this browser's file (OPFS), the rest pulled from their count
  out.pvId = await ev('pvOpen().id');
  out.linesMid = await ev("lv.line");
  await cdp("Page.reload", {}, sid);
  await sleep(300);
  await until('typeof frames === "object" && frames.length >= 1 && frame(1) && !!pvOpen()', "replayed", 30000);
  await ev("startMs=1e9");
  out.f1After = await ev("JSON.stringify(frame(1))");
  out.state1 = await ev("stateOf(frame(1))");
  out.clicks1 = await ev('ft("printGet",1)');
  await previewEnd();
  out.nf = await ev("frames.length");
  out.marksN = await ev("marks.length");
  out.job = await ev(fileText("strip.job"));
  out.pvJob = await ev(fileText("strip.preview.job"));
  out.f1End = await ev("JSON.stringify(frame(1))");
  // every line drawn once (none lost, none twice); the file whole
  out.linesEnd = await ev("lv.line");
  out.pvRecs = await opfsSave(out.strip, "strip", "pv");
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
  await cdp("Page.reload", {}, sid);
  await sleep(300);
  await until('typeof frames === "object" && frames.length === 6 && pvImg && marks.length === 6', "reloaded", 30000);
  out.nfReload = await ev("frames.length");
  out.said = await ev('document.getElementById("rst").textContent');
  out.pvRecs = await opfsSave(out.strip, "strip", "pv");
}

// the strip's scan data gone from this browser (OPFS cleared, as on
// another browser): the reload says so, nothing read from the box
async function missing(out) {
  await previewEnd();
  await sleep(500);
  out.cleared = await ev('(async()=>{const r=await navigator.storage.getDirectory();await r.removeEntry("strips",{recursive:true});return true})()');
  await ev('fetch("/_proxy/mark")');
  await cdp("Page.reload", {}, sid);
  await sleep(300);
  await until('typeof frames === "object" && /another browser/.test(document.getElementById("rst").textContent)', "missing said", 30000);
  out.said = await ev('document.getElementById("rst").textContent');
  out.err = await ev('document.getElementById("rst").classList.contains("err")');
  out.nf = await ev("frames.length");
  out.opfs = await ev(opfsLs(out.strip));
}

// another strip's sweep, posted with this page's token: it waits for an
// answer nobody gives (up to 30 s), holding the queue's head
const BLOCK = '(async()=>{await api("/api/strips",form({name:"zz-block"}));return (await post("/api/tasks",{strip:"zz-block",kind:"share",name:"blk",' +
  'window:{x:5000,y:5000,w:2000,h:1000,ppi:1000,bin:0},focus:{sweep:[-500,0,500],crop:{x:5000,y:5000,w:2000,h:500}},frames:[],then:"wait"})).id})()';

// a stored offset (o) for every holder + bucket the strip's frames plan
// at, alone or all together (the focus map, spec 2026-11-16): their
// windows carry it, no crops
const seedOffset = (o) => ev('(async()=>{const bs=new Set(),ns=frames.map(f=>f.n);' +
  'for(const g of [ns,...ns.map(n=>[n])]){await planFor(g);await ft("focusmapUse",fmHolder,0,0);' +
  'for(const t of await ft("tasks",cur,"share"))if(t.bucket)bs.add(t.bucket)}' +
  'await api("/api/focusmap",{method:"PUT",body:[...bs].map(b=>fmHolder+" "+b+" offset ' + o + ' 1 20261101\\n").join("")});' +
  'fm.ok=0;await mapBoot()})()');
async function batch(out) {
  await previewEnd();
  await ev("startMs=200");
  // a sweep held (its crops do not come: the hold file), then Stop: its
  // frame to retry. Unread, its crops fill Sancho's ring: it stays
  // running (focusing), it never gets to wait for the answer
  writeFileSync(hold, "");
  await pick(1);
  await key("Enter");
  await until('task && task.state === "running" && task.kind === "share" && !document.getElementById("stop").disabled', "sweep running", 30000);
  out.stopOn = await ev('[document.getElementById("stop").disabled,stateOf(frame(1))]');
  await ev('document.getElementById("stop").click()');
  await until(markIs(1, "retry"), "frame 1 to retry", 30000);
  out.stopped = await ev('[...tk.values()].filter(j=>j.kind==="share").map(j=>[j.state,j.reason])');
  rmSync(hold);
  // a stored offset from here on, the peek switch off: windows carry it
  // (no crops; with the peek on, the first would check it and hold the
  // windows after it behind its answer)
  await seedOffset(-300);
  await ev('ls("peek","0")');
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
  await until(fileHas("strip.review", '/^5 pending$/m'), "review kept");
  out.before = await ev(tasksNow + '.filter(x=>x[1]==="queued")');
  await cdp("Page.reload", {}, sid);
  await until('typeof tk === "object" && marks.length === 6 && [...tk.values()].filter(j=>j.kind==="share"&&!j.closed).length === 3', "rebuilt", 30000);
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
  await ev("landQ");
  out.landed = await ev("landed.slice()");
  const ls = await ev(opfsLs(out.strip));
  out.opfs = ls.map(f => f.name);
  out.opfsWhole = ls.filter(f => f.end).map(f => f.name);
  out.ledger = await ev('get("/api/ledger")');
  out.ops = await ev(OPS);
}

async function fail(out) {
  await previewEnd();
  // the data stream's retries short (stream.js's are about 9 min)
  await ev("SD.retryMs=Array(10).fill(100)");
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
  await until('document.getElementById("fbad").textContent', "the lost window said", 90000);
  await ev("landQ");
  await sleep(500);
  out.bad = await ev('document.getElementById("fbad").textContent');
  out.landedFail = await ev("landed.slice()");
  out.restarted = await ev('!document.getElementById("toast").hidden || !!startT || [...tk.values()].filter(j=>j.kind==="share").length > 1');
  out.name = await ev('[...tk.values()].find(j=>j.kind==="share").name');
  // every retry gone: the page stopped the task (the box drops its
  // records), said in the status row
  await until('[...tk.values()].some(j=>j.kind==="share"&&j.srv==="stopped")', "the task stopped", 30000);
  out.said = await ev('document.getElementById("rst").textContent');
  out.state = await ev('(async()=>(await api("/api/tasks")).tasks.filter(t=>t.kind==="share").map(t=>[t.state,t.reason]))()');
  out.landed = await ev("landed.slice()");
}

// Preview again after a preview that ended: the ended task (it holds the
// name "strip") dropped first, then a second preview runs and streams
async function again(out) {
  await previewEnd();
  out.first = await ev('[...tk.values()].filter(j=>j.kind==="preview").map(j=>j.id)');
  await ev('document.getElementById("again").click()');
  await until('[...tk.values()].some(j=>j.kind==="preview"&&!j.closed&&j.id!==' + out.first[0] + ') || /error|exists/i.test(document.getElementById("rst").textContent)', "second preview", 30000);
  out.said = await ev('document.getElementById("rst").textContent');
  await until('lv.line > 0 && frames.length >= 1', "second stream", 30000);
  out.midOpen = await ev("!!pvOpen()");
  await previewEnd();
  out.previews = await ev('get("/api/tasks").then(t=>JSON.parse(t).tasks.filter(x=>x.kind==="preview").map(x=>[x.id,x.name,x.state]))');
  out.nf = await ev("frames.length");
}

async function viewer(out) {
  await previewEnd();
  // tab A sends frame 1: its sweep held running (the crops held: unread,
  // they fill Sancho's ring)
  writeFileSync(hold, "");
  await ev("startMs=200");
  await pick(1);
  await key("Enter");
  await until('task && task.state === "running" && task.kind === "share"', "sweep running", 30000);
  // tab B (another device): a viewer; every request it makes recorded
  const b = await tab();
  await cdp("Network.enable", {}, b);
  await cdp("Page.navigate", { url: url + "#s=" + out.strip }, b);
  await until('typeof tk === "object" && !ctl() && document.querySelectorAll("#jobs tr").length > 1', "viewer", 30000, b);
  await until('/running/.test(document.getElementById("jobs").textContent)', "viewer's queue", 20000, b);
  out.viewerJobs = await ev('[...document.querySelectorAll("#jobs tr")].map(r=>[...r.cells].map(c=>c.textContent))', b);
  out.viewerSt = await ev('document.getElementById("rst").textContent', b);
  out.viewerTko = await ev('!document.getElementById("vw").hidden', b);
  out.viewerScan = await ev('(async()=>{try{await post("/api/tasks",{strip:cur,kind:"preview",name:"x",then:"home"});return "posted"}catch(e){return e.message}})()', b);
  await sleep(1500);
  out.viewerUrls = events.filter(e => e.sessionId === b && e.method === "Network.requestWillBeSent")
    .map(e => e.params.request.method + " " + new URL(e.params.request.url).pathname);
  // B takes over (confirmed): A's job ends, A watches
  await ev("window.confirm=()=>true", b);
  await ev('document.getElementById("tko").click()', b);
  await until('ctl() && !document.getElementById("rsm").hidden', "B controls, resume offered", 30000, b);
  await until("!ctl()", "A watches", 20000);
  out.aSt = await ev('document.getElementById("rst").textContent');
  out.aTko = await ev('!document.getElementById("vw").hidden');
  out.resumeText = await ev('document.getElementById("rsm").textContent', b);
  out.resume = await ev(fileText("strip.resume"), b);
  out.aTasks = await ev('get("/api/tasks").then(t=>JSON.parse(t).tasks.map(x=>[x.name,x.state,x.reason]))', b);
  // B restarts from failed: the task sent again, strip.resume deleted;
  // the crops come (the hold gone): B answers the sweep, the window lands
  await ev('document.getElementById("rsm").click()', b);
  await until('[...tk.values()].some(j=>j.kind==="share"&&!j.closed)', "restarted", 20000, b);
  out.resumeAfter = await ev(fileText("strip.resume"), b);
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent)).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})', b);
  rmSync(hold);
  try {
    await until('landed.includes(1)', "B's window landed", 90000, b);
  } catch (e) {
    throw new Error(e.message + "\nB: " + (await ev('JSON.stringify([stSeen,[...tk.values()].map(j=>[j.id,j.name,j.srv,j.crops,j.sharp,!!j.body])])', b)));
  }
  out.bTasks = await ev(tasksNow, b);
  out.ledger = await ev('get("/api/ledger")', b);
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
  await previewEnd();
  out.feeds = await ev("[__ops.feeds||0,__ops.detached||0]");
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
  await ev('(async()=>{info.emulsion="generic-bw";await ft("printEmulsion","generic-bw")})()');
  await ev('document.getElementById("inv").click()');
  await until(invOn + ' && inv.key.includes("|generic-bw|")', "inverted, generic-bw", 30000);
  out.emulsionPrints = (await ev("__ops.stripPrint||0")) - out.stripPrints;
}

// frame 1 confirmed, 2..5 skipped, the scan started
async function onlyFrame1() {
  await pick(1);
  await key("Enter");
  await until(fileHas("strip.review", '/^1 confirmed$/m'), "frame 1 confirmed");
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
  await until(fileHas("strip.review", '/^2 confirmed$/m'), "1 and 2 confirmed");
  for (const n of [3, 4, 5]) {
    await pick(n);
    await key("x");
  }
  await pick(2);
  await pick(1);
  await until(IDLE, "idle");
  // B1: frame 2's display key before the landing (eg moves with it)
  await ev('window.__k2=bcKey(2,edgeOf(frame(2)),"display")');
  // B6: a name being typed survives the landing (no re-pick)
  await ev('document.getElementById("name").value="typing"');
  await ev(OPS0);
  await ev("startMs=300");
  await ev("maybeStart()");
  await until('landed.includes(1) && landed.includes(2) && ' +
              '[...tk.values()].filter(j=>j.kind==="share").every(j=>j.closed)',
              "window landed", 180000);
  await ev("landQ");
  await until(IDLE, "idle after landing");
  out.land = await ev(OPS);
  out.nameKept = await ev('document.getElementById("name").value');
  out.landMovedKey = await ev('bcKey(2,edgeOf(frame(2)),"display")!==__k2');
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
  const f2 = (k, r) => fileHas("strip.print", '/\\[frame 2\\]\\n(name = .*\\n)?cmyd = ' + k +
                                '\\nrotate = ' + r + '\\n/');
  await until(f2("0 2 0 0", 90), "frame 2 saved");
  // frame 2 as the page holds it, and the saved print after the save
  // timer (300 ms)
  const f2Now = 'kOf(2).join()+"/"+turnOf(2)';
  const settle = async () => {
    await until(IDLE, "idle");
    await sleep(800);
    await until(IDLE, "idle");
  };
  // a click and a turn while strip.print is read (printSync in flight,
  // as after a load): dropped, the saved ones kept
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
  await until(IDLE, "strip.print read refused");
  await ev("click(0,1);turn(90)");
  await settle();
  out.readFail = [await ev("(2 in kk)||(2 in turns)||!!gen.ok"), await ev(f2("0 2 0 0", 90))];
  await ev("W.postMessage=__pm");
  await ev("printSync()");
  await until("gen.ok&&" + IDLE, "strip.print read");
  await pick(1);
  // a click once pick has sent printGet for a frame the page holds: the
  // click wins over the read
  await ev('pick(2);ft("name",2).then(()=>click(0,1))');
  await settle();
  out.pickHeld = await ev(f2Now);
  // resync: a click while printGet is in flight, a turn while rotation
  // is: both win over its answers
  await ev(OPS0);
  await ev('resync(2,new Error("probe"));click(0,1);ft("name",2).then(()=>turn(90))');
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
  // A1: in a lane, a quick call goes ahead of a queued heavy one
  await until(IDLE, "idle");
  await ev(OPS0);
  await ev('Promise.all([ft("stripPrint",1600),ft("stripPrint",1600),ft("previewPrint",3,200)])');
  out.jump = await ev("__seq.filter(x=>x[0]==='<')");
  // A1: a click on landed frame 1 while stripPrint runs on the strip
  // lane: #keys at once, its display answer before stripPrint's (D+1:
  // a print not in the cache)
  await pick(1);
  await until(IDLE, "1");
  await ev(OPS0);
  out.laneKeys = await ev('(()=>{inv.key="";inv.on=1;invRender();click(3,1);return ' + keysNow + '})()');
  await until(IDLE + "&&!inv.busy", "both answered", 30000);
  out.laneSeq = await ev("__seq.slice()");
  await ev("click(3,-1)");
  await ev("invToggle()");
  await until(IDLE + "&&!inv.busy", "idle");
  // a late print never draws over a newer one: frame 1 picked while not
  // landed (previewPrint, on the strip lane behind stripPrint), then
  // landed and redrawn (display, on the frames lane, answers first): the
  // display stays on screen
  await ev(`(async()=>{bcClear();landed.splice(landed.indexOf(1),1);
    ft("stripPrint",1600);const p=pick(1);landed.push(1);landed.sort((a,b)=>a-b);
    stateCtrls(1);redraw();await p})()`);
  await until(IDLE, "late print answered", 30000);
  out.lateBig = await ev(bigSum);
  await ev("(async()=>{bigPrint=null;await drawBig()})()");
  out.lateFresh = await ev(bigSum);
  // a call to both lanes answers with the frames lane's (W): not held
  // by a stripPrint running on the strip lane
  await until(IDLE, "idle");
  out.bothFast = await ev('(async()=>{let d=0;ft("stripPrint",1600).then(()=>d=1);' +
    'await ft("clicks",1,kOf(1));return d})()');
  await until(IDLE, "idle");
  // the strip lane refuses a call the frames lane takes: the caller has
  // W's answer, and W's strip.print is pushed to WS again
  await ev('window.__wm=WS.postMessage;window.__wo=1;WS.postMessage=(m,t)=>' +
    '__wm(__wo&&m.op==="clicks"?(__wo=0,{...m,op:"refused"}):m,t)');
  out.bothRefused = await ev('ft("clicks",1,[1,0,0,0]).then(()=>"ok",e=>e.message)');
  await until(IDLE, "lanes resynced", 30000);
  out.bothSame = await ev('(async()=>{const a=await ft.on(W,"printText"),' +
    'b=await ft.on(WS,"printText");return a===b})()');
  await ev("WS.postMessage=__wm");
  await ev('ft("clicks",1,kOf(1))');
  await until(IDLE, "idle");
}
// edits: the free-form edits end to end (tests/test_page.py test_page_frames):
// a drawn frame, split and merge with both presets and the buttons, undo and
// redo before anything is scanned, the cap, a frame drawn inside a queued
// window's own task, the half frame's JPEG, the reload and the dropped stack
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
// an edit is settled once its putJob has PUT strip.job (jobPut): reset
// before the action, wait after, so the next undoSnap reads the new text
const editStart = () => ev("jobPut=0");
const editSettled = () => until("jobPut", "edit settled");
async function framesMode(out) {
  await previewEnd();
  await ev("startMs=1e9"); // no countdown while the frames are edited
  out.scanPx = await ev("scanPx");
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
  const cut7 = await ev('(async()=>{const f=frame(7),j=jobFrames(await get(S("strip.job")))[7],b=j.box.split(" ").map(Number),m=25.4/525,t=Math.round((b[0]+b[2]/2)*1000)/1000;return f.x+(t-b[0])/m})()');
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
  await editStart();
  await ev('document.getElementById("un").click()');
  await until('frames.map(f=>[f.n,f.type,f.x]).join("|") !== undo0', "undone");
  await editSettled();
  out.undone = await ev("frames.map(f=>f.n)");
  await editStart();
  await ev('document.getElementById("rd").click()');
  await until('frames.map(f=>[f.n,f.type,f.x]).join("|") === undo0', "redone");
  await editSettled();
  out.redone = await ev("frames.map(f=>f.n)");
  // 51 edits: at most 50 stay (the byte cap may cut it further)
  await ev('window.n51=undo.up.length+undo.re.length');
  await ev("window.u0=undo.up[0]");
  await ev('(async()=>{for(let i=0;i<51;i++){const e=await undoSnap("crop",[1]);undoPush(e)}})()');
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
  await pick(nn);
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
  await ev("landQ");
  // the half frame (6) scans at the strip's ppi; its JPEG is the share
  // px x its own long side (the planned box's, 24 mm) / 36; 7 stays pending
  await ev("startMs=300");
  await pick(6);
  out.halfBefore = (await badges([6]))[0];
  await key("Enter");
  await until(fileHas("strip.review", '/^6 confirmed$/m'), "6 confirmed");
  out.halfState = (await badges([6]))[0];
  // only 6 is scanned here: 7 (a band below the film) would put one window
  // over half the strip, and its own JPEG is not the point
  await until("landed.includes(6) && [...tk.values()].every(j=>j.closed)", "landed", 120000);
  out.halfTask = await ev('(()=>{const j=[...tk.values()].find(j=>j.kind==="share"&&j.frames.includes(6));return j&&{frames:j.frames,body:j.body,state:j.state}})()');
  out.halfJob = await ev('get(S("strip.job"))');
  await ev("landQ");
  await pick(6);
  await until('!document.getElementById("dl").disabled', "6 write ready");
  await ev('document.getElementById("dl").click()');
  // the live JPEG has the plain name (decision 17): the Write's is _2
  const write6 = out.strip + "_frame06_2.jpg";
  await until('!!window.__blobs[' + JSON.stringify(write6) + ']', "6 written", 30000);
  out.halfJpeg = await fileB64(write6);
  // the reload keeps the frames and the stack
  await ev("startMs=1e9");
  await until('document.getElementById("un").disabled === false', "undo live");
  await cdp("Page.reload", {}, sid);
  await sleep(300);
  await until('frames.length && !pvOpen() && jobPut && undo.up.length', "reloaded", 90000);
  out.reload = { frames: await ev("frames.map(f=>f.n)"), undo: await ev("undo.up.length") };
  // a strip.job changed behind the page's back drops the stack
  await ev('(async()=>{const t=await get(S("strip.job"));await api(S("strip.job"),{method:"PUT",body:t.replace("next_frame = ","next_frame = 1")})})()');
  await cdp("Page.reload", {}, sid);
  await sleep(300);
  await until('frames.length && !pvOpen() && /undo history dropped/.test(document.getElementById("rst").textContent)', "reloaded 2", 90000);
  out.dropped = await ev('document.getElementById("rst").textContent');
}
// races: edits, undos and redos fired back to back, never waiting for one
// to settle (that wait hid these), strip.job's PUT held 600 ms; the probes
// look only once everything is quiet
const SLOW = 'window.__api0||(window.__api0=api,api=(p,o)=>o&&o.method==="PUT"&&/strip\\.job$/.test(p)?new Promise(r=>setTimeout(r,600)).then(()=>__api0(p,o)):__api0(p,o))';
// strip.undo's PUT held 10 s: a save that is not flushed lands after
// review() has read the stack back
const SLOWU = 'window.__api0||(window.__api0=api,api=(p,o)=>o&&o.method==="PUT"&&/strip\\.undo$/.test(p)?new Promise(r=>setTimeout(r,10000)).then(()=>__api0(p,o)):__api0(p,o))';
const FAST = 'window.__api0&&(api=__api0,delete window.__api0)';
const framesNow = 'frames.map(f=>[f.n,f.type,f.x]).join("|")';
const stacks = 'undo.up.length+"/"+undo.re.length';
// strip.undo on Sancho: [its @state is strip.job, its entries]
const STATE = '(async()=>{const u=await get(S("strip.undo"))||"",j=await get(S("strip.job"))||"",m=u.split(/^@state \\S+$/m);return [m.length===2&&norm(m[1].replace(/^\\n/,""))===norm(j),u.split("\\n").filter(l=>/^@(undo|redo) /.test(l)).length]})()';
const quiet = () => sleep(3000);
async function races(out) {
  await previewEnd();
  await ev("startMs=1e9");
  const f1 = await ev("frame(1)"), f6 = await ev("frame(6)");
  const y0 = Math.round(f1.y + f1.h + 8), y1 = y0 + 70;
  const x0 = Math.round(f6.x + f6.w + 12);
  out.s0 = await ev(framesNow);
  out.up0 = await ev("undo.up.length");
  await ev(SLOW);
  // two frames drawn back to back: one snapshot each, and the saved
  // @state is the strip.job the second add PUT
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
  // an undo whose save is pending when the strip changes: the save goes to
  // the strip it was for (review() resets cur's stacks; set here by hand)
  await ev('api("/api/strips",form({name:"zz-undo"}))');
  await ev('window.__cur=cur;window.__u=undo');
  await ev('undoEdit(-1).then(()=>{cur="zz-undo";undo={up:[],re:[]}})');
  await quiet();
  out.other = await ev('get(S("strip.undo"))');
  await ev("cur=__cur;undo=__u");
  out.ownState = await ev(STATE);
  out.own = await ev(stacks);
  // an undo, then review() of the strip at once (onSession does that): the
  // pending save is flushed before the stack is read back
  await ev(SLOWU);
  await ev('undoEdit(-1).then(()=>review(cur))');
  await sleep(500);
  await until("frames.length && !pvOpen() && jobPut", "reviewed", 90000);
  await sleep(11000);
  await ev(FAST);
  out.flush = [await ev(stacks), await ev('document.getElementById("rst").textContent')];
}
// edits2: what the edits mode leaves out (tests/test_page.py
// test_page_frames_more): the ops refused while the preview streams; a
// split's new frame's clicks through undo and redo; the selection after a
// merge and an undo; Ctrl-Z after a reload, then split and merge; a queued
// frame's split refused; an undo over a frame done since refused, one over
// a frame done before allowed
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
  await previewEnd();
  await ev("startMs=1e9");
  // the keys: Ctrl-Z and Ctrl-Shift-Z in both presets
  out.ctrl = await ev('["qwerty","dvorak"].map(p=>[KEYMAPS[p].ctrl.z,KEYMAPS[p].ctrl.Z])');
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
    ws: await ev('ft.on(WS,"printGet",' + made + ').then(a=>Array.from(a))'),
    shown: await ev(keysNow),
    file: await ev(fileText("strip.print")),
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
  // the reload (once strip.undo's debounced save has the strip.job); Ctrl-Z
  // then undoes the merge: the part and its clicks back
  await until(STATE + ".then(a=>a[0])", "strip.undo saved", 10000);
  await cdp("Page.reload", {}, sid);
  await sleep(300);
  await until('frames.length && !pvOpen() && jobPut && undo.up.length', "reloaded", 90000);
  await ev("startMs=1e9");
  await editStart();
  await ctrlKey("z");
  await until("frames.length === 7 && !!frame(" + made + ")", "merge undone after reload");
  await editSettled();
  out.reloadUndo = { n: await ev("frames.map(f=>f.n)"), k: await ev("kOf(" + made + ")") };
  // split and merge after the reload: 5 split (a new number), merged back
  await pick(5);
  await editStart();
  await key("c");
  await until("frames.length === 8", "5 split after reload");
  await editSettled();
  const made5 = await ev("Math.max(...frames.map(f=>f.n))");
  await editStart();
  await key("v");
  await until("frames.length === 7", "5 merged after reload");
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
  await ev("landQ");
  await ev("startMs=1e9");
  // an entry over frame 1 from before it landed (its started set empty):
  // the undo is refused
  await ev('(async()=>{const t=await get(S("strip.job"));const e=await undoSnap("crop",[1]);e.text=t.replace(/(\\[frame 1\\][^]*?window = )([\\d.]+)/,(m,a,b)=>a+(+b+0.5).toFixed(3));undo.up.push(e);e.started=[]})()');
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
async function mapCheck(out, button, cell = "0", ends = 0, near = 0) {
  await ev("startMs=1e9");
  await previewEnd();
  // the seed: frame 1's window as the page plans it, its holder +
  // bucket's offset; the peek switch on
  out.seed = await ev('(async()=>{await planFor([1]);await ft("focusmapUse",fmHolder,0,0);' +
    'const t=(await ft("tasks",cur,"share"))[0];' +
    'await api("/api/focusmap",{method:"PUT",body:fmHolder+" "+(t.bucket+' + near + ')+" offset "+(' + cell + ')+" 3 20261101\\n"});' +
    'ls("peek","1");document.getElementById("peek").checked=true;' +
    'fm.ok=0;await mapBoot();return {bucket:t.bucket,step:t.step,cell:(' + cell + ')}})()');
  await onlyFrame1();
  // a boolean: the task by value would carry its data (j.td's crops)
  await until("!!" + share1, "check posted", 30000);
  out.body = await ev(share1 + ".body");
  if (button) {
    await until('document.getElementById("fmd").open', "out-of-spec dialog", 60000);
    out.asked = await ev('document.getElementById("fmq").textContent');
    await ev('document.getElementById("' + button + '").click()');
  }
  await until((ends ? "" : "landed.includes(1) && ") +
              '[...tk.values()].filter(j=>j.kind==="share").every(j=>j.closed)',
              "window ended", 120000);
  out.more = await ev(share1 + ".more");
  out.checked = await ev("fmChecked");
  out.ledger = await ev('get("/api/ledger")');
  out.map = await ev('get("/api/focusmap")');
  out.focusFile = await ev(fileText("strip.focus"));
  out.fmw = await ev('document.getElementById("fmw").textContent');
}
const mapok = (out) => mapCheck(out, null);
const mapsweep = (out) => mapCheck(out, "fms");
const mapanyway = (out) => mapCheck(out, "fma");
const mapsweep2 = (out) => mapCheck(out, "fms", "2*t.step");
const mapsweepn = (out) => mapCheck(out, "fms", "-350");
const mapedge = (out) => mapCheck(out, "fms", "0", 1);
// the offset stored 50 above the window's bucket only (its nearest): the
// check around it
const mapnear = (out) => mapCheck(out, null, "0", 0, 50);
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
  out.ledger = await ev('get("/api/ledger")');
  out.focusFile = await ev(fileText("strip.focus"));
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
  out.state1 = await ev("stateOf(frame(1))");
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
  await cdp("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 1, mobile: false }, sid);
  await sleep(300);
  const { data } = await cdp("Page.captureScreenshot", { format: "png" }, sid);
  writeFileSync(join(dl, name + ".png"), Buffer.from(data, "base64"));
  return ev(LOOK);
}
async function lookAt(out, name) {
  out[name] = { wide: await look1(name + "-1280", 1280, 800),
                phone: await look1(name + "-390", 390, 844) };
  await cdp("Emulation.clearDeviceMetricsOverride", {}, sid);
}
async function look(out) {
  await cdp("Page.navigate", { url }, sid);
  await until('document.querySelectorAll("#res .res").length === 6', "landing");
  await lookAt(out, "landing");
  await scan(out);
  await previewEnd();
  await lookAt(out, "review");
  await cdp("Emulation.setEmulatedMedia", { features: [{ name: "prefers-reduced-motion", value: "reduce" }] }, sid);
  out.reduced = await ev('getComputedStyle(document.getElementById("pb")).animationName');
}

async function noholder(out) {
  await cdp("Page.navigate", { url }, sid);
  await until('document.querySelectorAll("#res .res").length === 6', "landing");
  // no default output (SCAN disabled until one is chosen): the quick
  // row's folder first, so the refusal is the holder id's
  await ev(FSA("granted", "granted"));
  await until('!!document.getElementById("oq-choose")', "output rows");
  await ev('document.getElementById("oq-choose").click()');
  await until('sessionStorage.getItem("oq")==="folder" && !document.getElementById("scan").disabled', "quick output chosen");
  await ev('(()=>{const h=document.getElementById("hid");h.value="";h.dispatchEvent(new Event("change"))})()');
  out.before = await ev('api("/api/strips").then(l=>l.length)');
  await ev('document.getElementById("scan").click()');
  await until('/holder id/.test(document.getElementById("st").textContent)', "refused");
  out.said = await ev('document.getElementById("st").textContent');
  out.after = await ev('api("/api/strips").then(l=>l.length)');
  out.hash = await ev("location.hash");
}

// the archive radios and the target panel against webdav_fake (A1): no
// target, a saved-but-untested http target, the 422 and 409 reasons, the
// blank-password rule, Clear, Test (which saves first) and the final
// clearing back to Local (not named `out`: main()'s result object is `out`)
async function connectionsPanel(out) {
  await bare();
  await settings();
  // no connections: the empty note, a usable form, v4 inputs
  out.empty = await ev('document.getElementById("tg-empty").hidden');
  out.emptyText = await ev('document.getElementById("tg-empty").textContent');
  out.inputs = await ev('["tg-name","tg-url","tg-user","tg-pass"].map(i=>{const e=document.getElementById(i);return [getComputedStyle(e).borderTopWidth,e.hasAttribute("style")]})');
  // 422: a bad URL is the server's reason, verbatim
  await ev('document.getElementById("tg-name").value="Bad";document.getElementById("tg-url").value="ftp://nas/x";document.getElementById("tg-user").value="u"');
  await ev('document.getElementById("tg-save").click()');
  await until('/^url: /.test(document.getElementById("tg-say").textContent)', "422 said", 30000);
  out.bad = await ev('document.getElementById("tg-say").textContent');
  // create Home NAS: the id from the name, the password write-only
  await ev('(()=>{document.getElementById("tg-name").value="Home NAS";' +
    'document.getElementById("tg-url").value=' + JSON.stringify(dav) + ';' +
    'document.getElementById("tg-user").value="u";' +
    'document.getElementById("tg-pass").value=' + JSON.stringify(PASS) + '})()');
  await ev('document.getElementById("tg-save").click()');
  await until('get("/api/connections").then(t=>/conn=home-nas\\n/.test(t)&&/password=set\\n/.test(t)&&/resume=untested\\n/.test(t))', "created", 30000);
  await until('!!document.querySelector(\'#tg-list button[data-act="test"]\')', "row buttons");
  out.saved = { say: await ev('document.getElementById("tg-say").textContent'),
                get: await ev('get("/api/connections")') };
  out.leakSave = await leaks();
  // the row's Test: the probe's dialect is stored
  await ev('document.querySelector(\'#tg-list button[data-act="test"]\').click()');
  await until('get("/api/connections").then(t=>/resume=content-range\\n/.test(t))', "tested", 30000);
  out.tested = await ev('document.getElementById("tg-say").textContent');
  out.testedGet = await ev('get("/api/connections")');
  out.leakTest = await leaks();
  // Edit the name: the id and the password stay
  await ev('document.querySelector(\'#tg-list button[data-act="edit"]\').click()');
  await ev('document.getElementById("tg-name").value="Home NAS 2";document.getElementById("tg-pass").value=""');
  await ev('document.getElementById("tg-save").click()');
  await until('get("/api/connections").then(t=>/name=Home NAS 2\\n/.test(t)&&/conn=home-nas\\n/.test(t)&&/password=set\\n/.test(t))', "edited", 30000);
  out.edited = await ev('get("/api/connections")');
  // Clear: only the password line, sent empty
  await ev('document.getElementById("tg-clear").click()');
  await until('get("/api/connections").then(t=>/password=unset\\n/.test(t))', "cleared", 30000);
  out.cleared = await ev('get("/api/connections")');
  // the Output select shows it; choosing sets the session's archive choice
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden', "landing");
  await ev('document.querySelectorAll("#landing .card")[1].click()');
  await until('[...document.querySelectorAll("#oa-conn option")].some(o=>o.value==="home-nas")', "select listed");
  out.select = await ev('[...document.querySelectorAll("#oa-conn option")].map(o=>[o.value,o.textContent])');
  await ev('document.getElementById("oa-conn").value="home-nas";document.getElementById("oa-conn").dispatchEvent(new Event("change"))');
  out.oa = await ev('sessionStorage.getItem("oa")');
  // 409: Save, Test and Delete refuse while the queue has a job
  out.blocker = await ev(BLOCK);
  await settings();
  await until('!document.getElementById("settings").hidden', "settings again");
  await ev('document.getElementById("tg-pass").value=' + JSON.stringify(PASS));
  await ev('document.getElementById("tg-save").click()');
  await until('/busy: a job is in progress/.test(document.getElementById("tg-say").textContent)', "409 save", 30000);
  out.busySave = await ev('document.getElementById("tg-say").textContent');
  await ev('document.querySelector(\'#tg-list button[data-act="test"]\').click()');
  await until('/busy: a job is in progress/.test(document.getElementById("tg-say").textContent)', "409 test", 30000);
  out.busyTest = await ev('document.getElementById("tg-say").textContent');
  await ev('window.confirm=()=>true;document.querySelector(\'#tg-list button[data-act="delete"]\').click()');
  await until('/busy: a job is in progress/.test(document.getElementById("tg-say").textContent)', "409 delete", 30000);
  out.busyDelete = await ev('document.getElementById("tg-say").textContent');
  await ev('api("/api/tasks/"+' + out.blocker + ',{method:"DELETE"})');
  // a reload keeps the saved connection visible (the 2026-11-15 bug)
  await cdp("Page.reload", {}, sid);
  await until('!!document.getElementById("tg-list")', "reload panel", 30000);
  await until('document.getElementById("tg-list").textContent.includes("Home NAS 2")', "reload list", 30000);
  out.reload = { name: await ev('document.getElementById("tg-list").querySelector("b").textContent'),
                 row: await ev('document.getElementById("tg-list").textContent'),
                 emptyHidden: await ev('document.getElementById("tg-empty").hidden'),
                 stateHidden: await ev('document.getElementById("tg-state").hidden'),
                 say: await ev('document.getElementById("tg-say").textContent') };
  // a second tab is a viewer: the note, no list, no empty form
  const t2 = await tab();
  await cdp("Page.navigate", { url: url + "#settings" }, t2);
  await until('/Not the controller/.test((document.getElementById("tg-state")||{}).textContent||"")', "viewer note", 30000, t2);
  out.viewer = { note: await ev('document.getElementById("tg-state").textContent', t2),
                 listHidden: await ev('document.getElementById("tg-list").hidden', t2),
                 formHidden: await ev('document.getElementById("tg-form").hidden', t2),
                 emptyHidden: await ev('document.getElementById("tg-empty").hidden', t2) };
  // the controller deletes it: list and select empty, the choice cleared
  await settings();
  await ev('window.confirm=()=>true');
  await ev('document.querySelector(\'#tg-list button[data-act="delete"]\').click()');
  await until('get("/api/connections").then(t=>t==="")', "deleted", 30000);
  await ev('location.hash=""');
  await until('!document.getElementById("landing").hidden', "landing after delete");
  await ev('document.querySelectorAll("#landing .card")[1].click()');
  await until('!document.getElementById("oa-row").hidden', "archive row");
  out.deleted = await ev('get("/api/connections").then(t=>t==="")');
  out.oaCleared = await ev('!sessionStorage.getItem("oa")');
  out.archScanOff = await ev('document.getElementById("scan").disabled');
}

// share output: the quick scan's live JPEG in the picked folder while
// the window scans (decision 17); the review's Write after it (_2, the
// full pipeline); no directory API -> the clear error (no share sheet);
// then the Write's own cases in a fresh folder. No downloads anywhere.
const QSW = 'document.getElementById("qsw").textContent';
async function folder(out) {
  await previewEnd();
  await onlyFrame1();
  await until('landed.includes(1) && [...tk.values()].every(j=>j.closed)', "landed", 120000);
  await ev("landQ");
  const base = out.strip + "_frame01";
  // 0. the live pair: there before the window's data ended, the .jpg in
  // more than one write
  await until('/^wrote /.test(' + QSW + ')', "live written", 60000);
  out.live = { said: await ev(QSW), files: await ev("window.__files"),
               calls: await ev("window.__calls"), closed: await ev("window.__closed"),
               aborts: await ev("window.__aborts") };
  out.liveJpeg = await fileB64(base + ".jpg");
  await pick(1);
  await until('!document.getElementById("dl").disabled', "write ready");
  await ev('document.getElementById("dl").click()');
  await until('/^wrote /.test(document.getElementById("rst").textContent)', "write after live", 30000);
  out.after = { said: await ev('document.getElementById("rst").textContent'),
                files: await ev("window.__files") };
  out.afterJpeg = await fileB64(base + "_2.jpg");
  // 1. Firefox / iOS: no folder API -> the error, nothing written
  const was = await ev("window.__writes");
  await ev('(()=>{Object.defineProperty(window,"showDirectoryPicker",{value:undefined,writable:true,configurable:true})})()');
  await ev('sessionStorage.setItem("oq","")');     // no folder: the session says so
  await ev('document.getElementById("dl").click()');
  await until('/cannot write to a folder/.test(document.getElementById("rst").textContent)', "no path said", 30000);
  out.noapi = { said: await ev('document.getElementById("rst").textContent'),
                writes: (await ev("window.__writes")) - was,
                shared: await ev("typeof sheetCache") };
  // 3. a fresh folder picked: the pair there
  await ev('sessionStorage.setItem("oq","folder")');
  await ev(FSA("prompt", "granted"));
  await ev('document.getElementById("oq-choose").click()');
  await until('window.__picked === 1', "folder picked", 10000);
  await ev('document.getElementById("dl").click()');
  await until('Object.keys(window.__blobs).length === 2 && /^wrote /.test(document.getElementById("rst").textContent)', "folder write", 30000);
  out.folder = { picked: await ev("window.__picked"), files: await ev("window.__files"),
                 requested: await ev("window.__requested") };
  // 4. again: the remembered handle (no picker), permission asked again on
  // its "prompt"; the base names are taken, so _2 for both
  await ev('document.getElementById("dl").click()');
  await until('Object.keys(window.__blobs).length === 4 && /_2\\.jpg/.test(document.getElementById("rst").textContent)', "suffix write", 30000);
  out.second = { picked: await ev("window.__picked"), files: await ev("window.__files"),
                 queried: await ev("window.__queried"), requested: await ev("window.__requested") };
  // 5. the stored handle's permission denied: said, nothing written, no
  // picker, no share
  await ev(FSA("prompt", "denied", "", false));
  await ev('document.getElementById("dl").click()');
  await until('/output folder: permission denied/.test(document.getElementById("rst").textContent)', "denied", 30000);
  out.denied = { said: await ev('document.getElementById("rst").textContent'),
                 files: await ev("window.__files"),
                 picked: await ev("window.__picked"), requested: await ev("window.__requested") };
  // 6. a write error: said; the created entry removed, no share
  await ev(FSA("granted", "granted", 'throw new Error("disk full");', false));
  await ev('document.getElementById("dl").click()');
  await until('/output folder: .*disk full/.test(document.getElementById("rst").textContent)', "write error", 30000);
  out.writebad = { said: await ev('document.getElementById("rst").textContent'),
                   files: await ev("window.__files"),
                   aborts: await ev("window.__aborts") };
  // 7. the .txt fails after the .jpg landed: the pair is one unit, the
  // .jpg goes too
  await ev(FSA("granted", "granted", 'if (/\\.txt$/.test(n)) throw new Error("txt refused");', false));
  await ev('document.getElementById("dl").click()');
  await until('/output folder: .*txt refused/.test(document.getElementById("rst").textContent)', "txt error", 30000);
  out.txtbad = { said: await ev('document.getElementById("rst").textContent'),
                 files: await ev("window.__files"), writes: await ev("window.__writes") };
  // 8. two quick taps: one write runs, the second tap does not race it
  await ev(FSA("granted", "granted", "", false));
  const w0 = await ev("window.__writes");
  await ev('document.getElementById("rst").textContent="";document.getElementById("dl").click();document.getElementById("dl").click()');
  await until('/^wrote /.test(document.getElementById("rst").textContent)', "double tap", 30000);
  await sleep(1500);
  out.double = { writes: (await ev("window.__writes")) - w0, files: await ev("window.__files"),
                 dl: await ev('document.getElementById("dl").disabled') };
}

// the Output rows: one per mode, no default; the gate, the session, a
// re-pick, a new tab's empty session, the sheet-only and Firefox shapes
async function outrows(out) {
  await bare();
  out.rows = { scan: await ev('document.getElementById("scan").disabled'),
               quick: await ev('document.getElementById("oq-say").textContent') };
  // a cancelled pick changes nothing
  await ev('void Object.defineProperty(window,"showDirectoryPicker",{value:async()=>{throw new DOMException("x","AbortError")},writable:true,configurable:true})');
  await ev('document.getElementById("oq-choose").click()');
  await until('document.getElementById("oq-say").textContent === "output folder: cancelled"', "cancel", 10000);
  out.cancel = { say: await ev('document.getElementById("oq-say").textContent'),
                 off: await ev('document.getElementById("scan").disabled'),
                 q: await ev('sessionStorage.getItem("oq")') };
  // a folder chosen this session, then re-picked
  await ev(FSA("granted", "granted"));
  await ev('document.getElementById("oq-choose").click()');
  await until('sessionStorage.getItem("oq") === "folder" && document.getElementById("oq-say").textContent === "folder: out"', "chosen", 10000);
  out.chosen = { say: await ev('document.getElementById("oq-say").textContent'),
                 picked: await ev("window.__picked") };
  await ev('window.__dir.name="out2"');
  await ev('document.getElementById("oq-choose").click()');
  await until('document.getElementById("oq-say").textContent === "folder: out2"', "repick", 10000);
  out.repick = { say: await ev('document.getElementById("oq-say").textContent'),
                 picked: await ev("window.__picked") };
  // Scan to archive: the quick row hides, the archive row shows, no conn
  await ev('document.querySelectorAll("#landing .card")[1].click()');
  await until('!document.getElementById("oa-row").hidden && document.getElementById("oq-row").hidden', "rows switch");
  out.archive = { quickHidden: await ev('document.getElementById("oq-row").hidden'),
                  archHidden: await ev('document.getElementById("oa-row").hidden'),
                  off: await ev('document.getElementById("scan").disabled'),
                  q: await ev('sessionStorage.getItem("oq")'),
                  say: await ev('document.getElementById("oa-say").textContent') };
  // back to quick: its previous choice comes back and SCAN follows it
  await ev('document.querySelectorAll("#landing .card")[0].click()');
  await until('!document.getElementById("oq-row").hidden && document.getElementById("oa-row").hidden && !document.getElementById("scan").disabled', "rows back");
  out.back = { say: await ev('document.getElementById("oq-say").textContent'),
               off: await ev('document.getElementById("scan").disabled') };
  // a new tab starts with neither (its own session) and is a viewer
  const t2 = await tab();
  await cdp("Page.navigate", { url }, t2);
  await until('document.getElementById("oq-row")', "new tab", 30000, t2);
  out.reset = { q: await ev('sessionStorage.getItem("oq")', t2),
                a: await ev('sessionStorage.getItem("oa")', t2),
                off: await ev('document.getElementById("scan").disabled', t2) };
  await ev('document.querySelectorAll("#landing .card")[1].click()', t2);
  await until('/viewer/.test((document.getElementById("oa-say")||{}).textContent||"")', "new tab viewer", 10000, t2);
  out.reset.viewer = true;
  // a connection without partial PUT (dav: resume=none) cannot take the
  // live JPEG: SCAN stays off, the row says so (decision 17)
  const body = "name=One\nurl=" + dav + "\nuser=u\npassword=p\n";
  await ev('api("/api/connections/one?create=1",{method:"PUT",body:' + JSON.stringify(body) + '})');
  await ev('api("/api/connections/one/test",{method:"POST"})');
  await ev("outRefresh()");
  await until('[...document.querySelectorAll("#oq-conn option")].some(o=>o.value==="one")', "quick select listed");
  await ev('document.getElementById("oq-conn").value="one";' +
           'document.getElementById("oq-conn").dispatchEvent(new Event("change"))');
  await until('sessionStorage.getItem("oq")==="c:one"', "connection picked");
  out.none = { say: await ev('document.getElementById("oq-say").textContent'),
               off: await ev('document.getElementById("scan").disabled'),
               ready: await ev("outReady()"),
               resume: await ev('conns.find(c=>c.id==="one").resume') };
  // iOS / Firefox: no folder API, no share sheet: a connection only,
  // SCAN off until one is chosen
  await ev('document.getElementById("oq-conn").value="";' +
           'document.getElementById("oq-conn").dispatchEvent(new Event("change"))');
  await ev('(()=>{Object.defineProperty(window,"showDirectoryPicker",{value:undefined,writable:true,configurable:true})})()');
  await ev("outSession()");
  await until('/^choose a connection/.test(document.getElementById("oq-say").textContent)', "connection-only row", 10000);
  out.noDir = { say: await ev('document.getElementById("oq-say").textContent'),
                off: await ev('document.getElementById("scan").disabled'),
                btn: await ev('document.getElementById("oq-choose").hidden'),
                q: await ev('sessionStorage.getItem("oq")'),
                options: await ev('[...document.querySelectorAll("#oq-conn option")].map(o=>o.textContent)'),
                sheet: await ev('typeof canShareFiles + "/" + typeof sheetCache') };
}

// the target panel over https: the fake DAV's self-signed cert, the result and the CA hint
async function outtls(out) {
  await bare();
  await settings();
  await ev('document.getElementById("tg-name").value="Home"');
  await fillTarget(dav);
  await ev('document.getElementById("tg-save").click()');
  await until('get("/api/connections").then(t=>/conn=home\\n/.test(t))', "saved", 30000);
  await until('!!document.querySelector(\'#tg-list button[data-act="test"]\')', "connection row");
  await ev('document.querySelector(\'#tg-list button[data-act="test"]\').click()');
  await until('/^(tested: |target: TLS: )/.test(document.getElementById("tg-say").textContent)', "probe answered", 60000);
  out.said = await ev('document.getElementById("tg-say").textContent');
  out.note = await ev('document.getElementById("tg-note").textContent');
}

// the upload route's requests counted; fail(k): the k-th from now (or
// every one, k < 0) answered 502 by the page itself
const UPHOOK = `(()=>{if(!window.__f0)window.__f0=window.fetch;window.__up=[];window.__k=0;
  window.__fail=-2;window.fetch=(u,o)=>{if(/\\/upload\\?/.test(u)){window.__up.push(String(u));
  if(window.__fail===-1||window.__k++===window.__fail)return Promise.resolve(new Response(
  '{"error":"target: 503 on PUT","fatal":false}',{status:502}))}return window.__f0(u,o)}})()`;
// each upload request with whether a quick-scan window's data was still
// coming then (the live JPEG's segments during the scan)
const LIVEUP = `(()=>{window.__live=[];const f=window.fetch;window.fetch=(u,o)=>{
  if(/\\/upload\\?/.test(u))window.__live.push([String(u),[...tk.values()].some(j=>
  j.kind==="share"&&j.td&&j.td.state==="open"),o&&o.body?o.body.byteLength:0]);return f(u,o)}})()`;
async function quickconn(out) {
  await previewEnd();
  // the connection chosen before the window scans: its JPEG goes there
  // as it is encoded, in small segments (decision 17)
  const body = "name=Home\nurl=" + dav + "\nuser=u\npassword=p\n";
  await ev('api("/api/connections/home?create=1",{method:"PUT",body:' +
           JSON.stringify(body) + '})');
  await ev('api("/api/connections/home/test",{method:"POST"})');
  await ev("outRefresh()");
  await until('[...document.querySelectorAll("#oq-conn option")].some(o=>o.value==="home")', "quick select listed");
  await ev('document.getElementById("oq-conn").value="home";' +
           'document.getElementById("oq-conn").dispatchEvent(new Event("change"))');
  await until('sessionStorage.getItem("oq")==="c:home" && outReady()', "quick connection");
  out.say = await ev('document.getElementById("oq-say").textContent');
  await ev("UP_SEG=16384");
  await ev(LIVEUP);
  await onlyFrame1();
  await until('landed.includes(1) && [...tk.values()].every(j=>j.closed)', "landed", 120000);
  await ev("landQ");
  await until('/^wrote /.test(document.getElementById("qsw").textContent)', "live relayed", 60000);
  out.live = { said: await ev('document.getElementById("qsw").textContent'), up: await ev("window.__live") };
  await pick(1);
  await until('!document.getElementById("dl").disabled', "write ready");
  await ev("UP_SEG=1024;UP_RETRY=[300,300]");
  // the second request answered 502 once: the same segment again
  await ev(UPHOOK);
  await ev("window.__fail=1");
  await ev('document.getElementById("dl").click()');
  await until('/^wrote /.test(document.getElementById("rst").textContent)', "relayed", 60000);
  out.first = { said: await ev('document.getElementById("rst").textContent'),
                up: await ev("window.__up") };
  // again: the free names
  await ev(UPHOOK);
  await ev('document.getElementById("dl").click()');
  await until('/^wrote .*_3\\.jpg/.test(document.getElementById("rst").textContent)', "relayed _3", 60000);
  out.second = { said: await ev('document.getElementById("rst").textContent') };
  // every request refused: the retry's Cancel ends it
  await ev(UPHOOK);
  await ev("UP_RETRY=[60000];window.__fail=-1");
  await ev('document.getElementById("dl").click()');
  await until('!document.getElementById("dlc").hidden', "retry with Cancel", 30000);
  out.retry = await ev('document.getElementById("rst").textContent');
  await ev('document.getElementById("dlc").click()');
  await until('/upload cancelled/.test(document.getElementById("rst").textContent)', "cancelled", 10000);
  out.cancel = { said: await ev('document.getElementById("rst").textContent'),
                 hidden: await ev('document.getElementById("dlc").hidden'),
                 dl: await ev('document.getElementById("dl").disabled') };
}

// quicktus: a resume=tus connection (decision 18): frame 1's JPEG kept
// as encoded and uploaded (creation, PATCH) at its last row, while the
// window's data still comes; then its .jpg.txt
async function quicktus(out) {
  await previewEnd();
  const body = "name=Cloud\nurl=" + dav + "\nuser=u\npassword=p\n";
  await ev('api("/api/connections/cloud?create=1",{method:"PUT",body:' +
           JSON.stringify(body) + '})');
  out.test = await ev('api("/api/connections/cloud/test",{method:"POST"})');
  await ev("outRefresh()");
  await until('[...document.querySelectorAll("#oq-conn option")].some(o=>o.value==="cloud")', "quick select listed");
  await ev('document.getElementById("oq-conn").value="cloud";' +
           'document.getElementById("oq-conn").dispatchEvent(new Event("change"))');
  await until('sessionStorage.getItem("oq")==="c:cloud" && outReady()', "quick connection");
  out.say = await ev('document.getElementById("oq-say").textContent');
  await ev("UP_SEG=16384");
  await ev(LIVEUP);
  await onlyFrame1();
  await until('landed.includes(1) && [...tk.values()].every(j=>j.closed)', "landed", 120000);
  await ev("landQ");
  await until('/^wrote /.test(document.getElementById("qsw").textContent)', "live relayed", 60000);
  out.live = { said: await ev('document.getElementById("qsw").textContent'), up: await ev("window.__live") };
}

// qsstall: the connection's second request on (the first segment after
// the header) refused 502 four times, retried after 2.5 s each: the
// window's lines keep coming meanwhile; sampled, the live write's queue
async function qsstall(out) {
  await previewEnd();
  const body = "name=Home\nurl=" + dav + "\nuser=u\npassword=p\n";
  await ev('api("/api/connections/home?create=1",{method:"PUT",body:' +
           JSON.stringify(body) + '})');
  await ev('api("/api/connections/home/test",{method:"POST"})');
  await ev("outRefresh()");
  await until('[...document.querySelectorAll("#oq-conn option")].some(o=>o.value==="home")', "quick select listed");
  await ev('document.getElementById("oq-conn").value="home";' +
           'document.getElementById("oq-conn").dispatchEvent(new Event("change"))');
  await until('sessionStorage.getItem("oq")==="c:home" && outReady()', "quick connection");
  await ev("UP_SEG=16384;UP_RETRY=[2500,2500,2500,2500]");
  await ev(`(()=>{const f=window.fetch;window.__k=0;window.__stall=[];window.fetch=(u,o)=>{
    if(/\\/upload\\?/.test(u)){const k=window.__k++;window.__stall.push(String(u));
    if(k>=1&&k<=4)return Promise.resolve(new Response('{"error":"target: 503 on PUT","fatal":false}',{status:502}))}
    return f(u,o)}})()`);
  await onlyFrame1();
  await until("window.__k >= 2", "stalled", 120000);
  // the queue while the segment waits
  const S = '(()=>{const q=[...qsOn.values()][0];return q?{jobs:q.jobs,got:q.got,fed:q.fed}:null})()';
  const samples = [];
  while ((await ev("window.__k")) < 6 && samples.length < 300) {
    const v = await ev(S);
    if (v) samples.push(v);
    await sleep(100);
  }
  out.samples = samples;
  await until('/^wrote /.test(document.getElementById("qsw").textContent)', "live relayed", 120000);
  out.said = await ev('document.getElementById("qsw").textContent');
  out.up = await ev("window.__stall");
}

// qsswitch: frame 1's jpegBegin held on WS; another strip opened while
// it waits; then released: nothing left in the folder; back on the
// strip, frame 1 opens on the engine again (its slot was let go)
async function qsswitch(out) {
  await previewEnd();
  await ev(`(()=>{const pm=WS.postMessage.bind(WS);window.__jb=null;window.__held=0;
    WS.postMessage=(m,t)=>{if(m&&m.op==="jpegBegin"&&!window.__jb){window.__jb=m.a;window.__held=1;
    window.__go=()=>pm(m,t);return}return pm(m,t)}})()`);
  await onlyFrame1();
  await until("window.__held", "jpegBegin held", 120000);
  const s = out.strip;
  await ev('location.hash="#s=zz_other"');
  await until('cur === "zz_other" && qsOn.size === 0', "other strip", 30000);
  await ev("window.__go()");
  await sleep(1500);
  out.away = { files: await ev("window.__files"), aborts: await ev("window.__aborts"),
               said: await ev('(document.getElementById("qsw")||{}).textContent||""') };
  await ev('location.hash="#s=' + s + '"');
  await until('cur === ' + JSON.stringify(s) + ' && pvOk && !sv.live', "back", 90000);
  out.probe = await ev(`(async()=>{try{const r=await wpost(WS,"jpegBegin",[],window.__jb);
    await wpost(WS,"jpegAbort",[],[r.handle]);return "ok"}catch(e){return String(e.message||e)}})()`);
  out.files = await ev("window.__files");
}

// livestop: frame 1's window paced (tests/test_page.py), Stop while its
// live JPEG is being written: the folder's writable aborted, no file left
async function livestop(out) {
  await previewEnd();
  await onlyFrame1();
  const base = out.strip + "_frame01";
  await until('/writing \\S+ [1-9]\\d* %/.test(document.getElementById("qsw").textContent)', "live writing", 120000);
  out.mid = { said: await ev('document.getElementById("qsw").textContent'),
              files: await ev("window.__files"), calls: await ev("window.__calls") };
  await ev('document.getElementById("stop").click()');
  await until('/not kept/.test(document.getElementById("qsw").textContent)', "live aborted", 60000);
  await until('[...tk.values()].every(j=>j.closed)', "stopped", 60000);
  out.stopped = { said: await ev('document.getElementById("qsw").textContent'),
                  files: await ev("window.__files"), aborts: await ev("window.__aborts"),
                  tasks: await ev(tasksNow), base };
}

// a tested connection on the fake DAV: the archive row's choice, this session
async function arcTarget() {
  const body = "name=Home\nurl=" + dav + "\nuser=u\npassword=p\n";
  await ev('api("/api/connections/home?create=1",{method:"PUT",body:' +
           JSON.stringify(body) + '})');
  await ev('api("/api/connections/home/test",{method:"POST"})');
  await ev("outRefresh()");
  await until('[...document.querySelectorAll("#oa-conn option")].some(o=>o.value==="home")', "connection listed");
  await ev('document.getElementById("oa-conn").value="home";' +
           'document.getElementById("oa-conn").dispatchEvent(new Event("change"))');
  await until('sessionStorage.getItem("oa")==="home" && !document.getElementById("scan").disabled', "archive connection");
}
// archive mode: the landing up to the review of an archive strip (film
// bw | colour picked by hand)
async function arcScanStart(out, film) {
  await cdp("Page.navigate", { url }, sid);
  await until('document.querySelectorAll("#res .res").length === 6 && document.getElementById("em").options.length > 0', "landing");
  await ev('(()=>{const h=document.getElementById("hid");h.value="24x217-a";h.dispatchEvent(new Event("change"))})()');
  // the map seeded at 6300 but for area 2 (cells 4, 5: frame 1's band):
  // one block to sweep (each sweep is 5-7 fake crops), every frame a cell
  await ev('(async()=>{let t="";for(let b=0;b<44;b++)if(b!==4&&b!==5)t+="24x217-a 6300 "+b+" 0 3 20261101\\n";' +
    'await api("/api/focusmap",{method:"PUT",body:t});await ft("focusmapLoad",await get("/api/focusmap"))})()');
  await ev('document.querySelectorAll("#landing .card")[1].click()');
  await arcTarget();
  await ev('document.querySelector(\'#arcf input[value="' + film + '"]\').click()');
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  out.strip = await ev("cur");
}
async function arcland(out) {
  await cdp("Page.navigate", { url }, sid);
  await until('document.querySelectorAll("#res .res").length === 6 && document.getElementById("em").options.length > 0', "landing");
  await ev('(()=>{const h=document.getElementById("hid");h.value="24x217-a";h.dispatchEvent(new Event("change"))})()');
  await ev('document.querySelectorAll("#landing .card")[1].click()');
  // no connection this session: the archive row's say and SCAN off
  await until('!document.getElementById("oa-row").hidden', "archive row");
  out.noConn = await ev('document.getElementById("scan").disabled');
  out.resHidden = await ev('document.getElementById("res").closest("section").hidden');
  out.film = await ev('!document.getElementById("arcf").hidden');
  // an emulsion pick presets the toggle (decision 9)
  out.presets = await ev(`(()=>{const em=document.getElementById("em"),r={};
    for(const e of ems){em.value=e.id;em.dispatchEvent(new Event("change"));
      r[e.mode]=document.querySelector('#arcf input:checked').value}return r})()`);
  // a hand pick sticks (until the emulsion changes again)
  await ev('document.querySelector(\'#arcf input[value="colour"]\').click()');
  out.picked = await ev('document.querySelector("#arcf input:checked").value');
  await arcTarget();
  out.scanOk = await ev('!document.getElementById("scan").disabled');
  await ev('document.getElementById("scan").click()');
  await until('location.hash.startsWith("#s=")', "review");
  out.scan = await ev('fetch(S("strip.scan"),{headers:H()}).then(r=>r.text())');
  // back to quick: #res again, once the preview ended (a page loaded while
  // a task runs opens that task's strip, not the landing)
  await until('api("/api/tasks").then(q=>!q.tasks.some(x=>/running|waiting/.test(x.state)))', "preview ended", 60000);
  await cdp("Page.navigate", { url }, sid);
  await until('document.querySelectorAll("#res .res").length === 6', "landing again");
  await ev('document.querySelectorAll("#landing .card")[0].click()');
  out.resBack = await ev('!document.getElementById("res").closest("section").hidden');
}
// archive: an archive strip end to end against the fake: the estimate
// with Go, one fake sweep per missing block (focus tasks, the map PUT),
// one archive task per frame, the detach, "you can close this page"
async function archive(out) {
  await until('/blocks to measure/.test((document.getElementById("arcq")||{}).textContent||"")', "estimate", 120000);
  out.estimate = await ev('document.getElementById("arcq").textContent');
  await ev('document.getElementById("arcgo").click()');
  await until('/you can close this page/.test(document.getElementById("rst").textContent)', "posted", 240000);
  out.status = await ev('document.getElementById("rst").textContent');
  out.tasks = await ev('api("/api/tasks").then(q=>q.tasks.map(t=>[t.kind,t.name,t.state]))');
  out.conns = await ev('api("/api/tasks").then(q=>q.tasks.filter(t=>t.kind==="archive").map(t=>t.conn))');
  out.detached = await ev('api("/api/tasks").then(q=>q.detached)');
  out.ctlAfter = await ev("ctl()");
}
// the detached job runs to its end; the page claims the session again
// (no job holds it) and reads the map the sweeps wrote
async function archiveEnd(out) {
  await archive(out);
  await until('api("/api/tasks").then(q=>!q.detached&&!q.tasks.some(t=>/queued|running|waiting/.test(t.state)))', "job end", 300000);
  out.end = await ev('api("/api/tasks").then(q=>q.tasks.filter(t=>t.kind==="archive").map(t=>[t.name,t.state,t.reason]))');
  await ev("claim(0)");
  out.map = await ev('fetch("/api/focusmap",{headers:H()}).then(r=>r.text())');
}
// arccancel: the estimate's Cancel posts nothing
async function arccancel(out) {
  await until('document.getElementById("arcq")', "estimate", 120000);
  await ev('document.getElementById("arcno").click()');
  out.status = await ev('document.getElementById("rst").textContent');
  out.tasks = await ev('api("/api/tasks").then(q=>q.tasks.filter(t=>t.kind!=="preview").length)');
}
// arcconfirm: every frame confirmed (Enter) while the estimate waits and
// the countdown run out: nothing posted; then Go: the archive's tasks
const kindsNow = 'api("/api/tasks").then(q=>q.tasks.map(t=>t.kind))';
async function arcconfirm(out) {
  await until('document.getElementById("arcq")', "estimate", 120000);
  await ev("startMs=300");
  for (const f of await ev("frames.map(f=>f.n)")) {
    await pick(f);
    await key("Enter");
  }
  await until(fileHas("strip.review", '/^1 confirmed$/m'), "frame 1 confirmed");
  await ev("maybeStart()");
  await sleep(3000);
  out.confirmed = await ev('Object.values(dec).filter(d=>d==="confirmed").length');
  out.kindsBefore = await ev(kindsNow);
  if (out.kindsBefore.includes("share")) return;
  await archive(out);
  out.kinds = await ev(kindsNow);
  out.bodies = await ev('api("/api/tasks").then(q=>q.tasks.filter(t=>t.kind==="archive").map(t=>t.conn))');
}
// quickkind: quick scan, frame 1 confirmed, the rest skipped: a share task
async function quickkind(out) {
  await ev("startMs=1e9");
  await previewEnd();
  await onlyFrame1();
  await until("!!" + share1, "window posted", 30000);
  out.kinds = await ev(kindsNow);
  out.body = await ev(share1 + ".body");
}
// arcview: after archive's detach, a second tab (a viewer: the job is
// detached) shows the progress line; Take over asks first (dismissed:
// nothing ends); Stop archive attaches and stops the queued and running
// tasks; the failed frames are then offered again
async function arcview(out) {
  await archive(out);
  const t2 = await tab();
  await cdp("Page.navigate", { url }, t2);
  await until('/^Archive /.test((document.getElementById("arcv")||{}).textContent||"")', "progress", 60000, t2);
  out.line = await ev('document.getElementById("arcv").textContent', t2);
  out.viewer = await ev('!ctl()', t2);
  await ev('window.confirm=()=>{window.__asked=1;return false}', t2);
  await ev('document.getElementById("tko").click()', t2);
  await until('window.__asked===1', "asked", 10000, t2);
  out.asked = true;
  out.stillDetached = await ev('api("/api/tasks").then(q=>q.detached)', t2);
  await ev('window.confirm=()=>true', t2);
  await until('!!document.getElementById("arcstop")', "stop offered", 20000, t2);
  await ev('document.getElementById("arcstop").click()', t2);
  await until('api("/api/tasks").then(q=>!q.tasks.some(t=>t.kind==="archive"&&/queued|running/.test(t.state)))', "stopped", 60000, t2);
  out.after = await ev('api("/api/tasks").then(q=>q.tasks.filter(t=>t.kind==="archive").map(t=>t.state))', t2);
  out.again = await until('!!document.getElementById("arcre")', "rescan offered", 20000, t2).catch(() => false);
}

try { main: {
  await connect();
  sid = await tab();
  const out = {};
  const arc = { archive: archiveEnd, arccancel, arcview, arcconfirm };
  if (arc[mode]) await arcScanStart(out, "colour");
  else if (mode !== "noholder" && mode !== "look" && mode !== "arcland" &&
           mode !== "outrows" && mode !== "conns" && mode !== "outtls")
    await scan(out);
  await ({ full, replay, reopen, missing, batch, fail, viewer, again, live, noholder, mapok, mapsweep, mapanyway, mapsweep2, mapsweepn, mapedge, mapnear, peekoff, edge, speed, edits: framesMode, edits2: frames2Mode, races, look, arcland, outrows, conns: connectionsPanel, folder, outtls, quickconn, livestop, qsstall, qsswitch, quicktus, quickkind, ...arc })[mode](out);
  console.log(JSON.stringify(out));
} } catch (e) {
  console.error(String(e && e.stack || e));
  process.exitCode = 1;
} finally {
  try { ws && ws.close(); } catch (e) {}
  proc.kill();
  await sleep(200);
  rmSync(prof, { recursive: true, force: true });
}
