// SPDX-License-Identifier: GPL-2.0-or-later
// The page end to end in a headless Chromium (DevTools protocol over
// node's WebSocket; node >= 22): a user's choices, keys and drags against
// ftwebd on its fake scanner (ftwebd_fake), through tests/test_page.py's
// proxy (the preview's raw paced, focus crops given a known peak, holds
// and cuts), the downloads saved to a folder. tests/test_page.py checks
// them.
//
//   node page_e2e.mjs <chromium> <http://127.0.0.1:port/> <download dir> <mode> [hold file]
//
// Prints one JSON line. Modes:
// full: landing, SCAN, the review while the preview streams, a crop,
//   the windows posted per window (the first sweeps, the page answers it,
//   the rest carry its offset), the downloads, a rescan.
// replay: frame 1 judged while the preview streams, the page reloaded
//   (the raw replayed), the preview's end.
// batch: the queue: a sweep held and stopped; windows queued behind
//   another strip's waiting task; unconfirm (DELETE + re-post); a
//   reload; Clear; the rest landing.
// fail: the window does not come (the proxy drops it until the page asks
//   GET /_proxy/open); then it lands as a later window would.
// viewer: a second tab (another device) watches, takes over (the first
//   tab's job ends), restarts from failed.
// live: the live bar's rows while the preview scans, Invert on and off
//   while it streams (the strip in so far), left on to its end, then off
//   and on again.
// noholder: the landing without a holder id: SCAN refused (planning is
//   blocked), no strip made.
// mapok / mapsweep / mapanyway: the map seeded for frame 1's window
//   (its centre cell at 0, conf 3), frame 1 alone confirmed: the
//   pre-scan check (3 crops around 0); in spec (mapok), out of spec
//   then "Sweep and update" (mapsweep) or "Scan anyway" (mapanyway).
// mapsweep2 / mapsweepn: mapsweep with the cell at 2 steps / at -350
//   (off the sweep's 0-centred grid).
// mapedge: mapsweep whose sweep finds no peak: the window ends unscanned.
// edge: nothing in the map, frame 1 alone: its sweep rises to the end
//   of the reach: "focus calibration required", not scanned.
import { spawn } from "node:child_process";
import { mkdtempSync, readFileSync, existsSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const [chrome, url, dl, mode, hold] = process.argv.slice(2);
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
  throw new Error("timed out: " + what + " (status: " + st + ")\n" + String(log).slice(-800));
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
// this strip's window tasks as the page holds them: [id, state, frames, name]
const tasksNow = '[...tk.values()].filter(j=>j.kind!=="preview").map(j=>[j.id,j.state,j.frames,j.name]).sort((a,b)=>a[0]-b[0])';
// the states drawn on the strip bar's frame boxes, and their labels
// (number and state word) as drawn, per frame
const badges = ns => ev("[" + ns + '].map(n=>marks.find(m=>m.n===n).state)');
const labels = () => ev("marks.map(m=>m.text)");
const markIs = (n, s) => 'marks.some(m=>m.n===' + n + '&&m.state===' + JSON.stringify(s) + ')';
const pick = async n => { await ev("pick(" + n + ")"); await until("sel === " + n, "frame " + n); };

// the landing page, SCAN, the review: the live bar and frame 1 while the
// preview streams (the proxy paces its raw)
async function scan(out) {
  await cdp("Page.navigate", { url }, sid);
  await until('document.querySelectorAll("#res .res").length === 6 && document.getElementById("em").options.length > 0', "landing");
  out.res = await ev('[...document.querySelectorAll("#res .res")].map(b=>b.textContent)');
  out.holder = await ev('document.getElementById("holder").selectedOptions[0].textContent');
  out.recent = await ev('document.getElementById("recent").textContent');
  out.token = await ev("tok");
  await ev('document.querySelector("#res .res[data-ppi=\\"1220\\"]").click()');
  // the holder loaded (the focus map's key), remembered per browser
  await ev('(()=>{const h=document.getElementById("hid");h.value="24x217-a";h.dispatchEvent(new Event("change"))})()');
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
  out.scanFile = await ev(fileText("files/strip.scan"));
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
  // frame 6 (half) is under construction: Enter refused
  await pick(6);
  out.uc = (await badges([6]))[0];
  await key("Enter");
  out.ucSaid = await ev('document.getElementById("rst").textContent');
  // 4 skipped (x), 5 confirmed: none pending, the scan starts
  await pick(4);
  await key("x");
  await until("sel === 5", "frame 5");
  await ev('window.stSeen=[];new MutationObserver(()=>stSeen.push(document.getElementById("rst").textContent+" |band "+(fzAt&&fzAt[2]))).observe(document.getElementById("rst"),{childList:true,characterData:true,subtree:true})');
  await ev('window.ppinSeen=[];new MutationObserver(()=>ppinSeen.push(document.getElementById("ppin").textContent)).observe(document.getElementById("ppin"),{childList:true,characterData:true,subtree:true})');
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
  out.ppin = await ev("ppinSeen.filter(x=>x)");
  out.plot = await ev("!!plotted");
  // downloads: frame 1 and every landed frame
  await pick(1);
  await until('!document.getElementById("dl").disabled', "download ready");
  await ev('document.getElementById("dl").click()');
  await ev('document.getElementById("all").click()');
  const want = [out.strip + "_frame01.jpg", out.strip + "_frame01.jpg.txt", out.strip + ".zip"];
  for (let t = 0; t < 600 && !want.every(f => existsSync(join(dl, f))); t++) await sleep(100);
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
  out.files = await ev('api(S("files")).then(l=>l.map(f=>f.name))');
}

async function replay(out) {
  await ev("startMs=1e9");
  await key("w");
  await until(fileHas("strip.print", '/\\[frame 1\\]\\ncmyd = 1 0 0 0\\n/'), "frame 1 clicked");
  await key("Enter");
  await until(fileHas("strip.review", '/^1 confirmed$/m'), "frame 1 confirmed");
  out.confirmedMid = await ev("!!pvOpen()");
  out.pvJobMid = await ev(fileText("strip.preview.job"));
  // a reload while the preview still comes: the raw replayed from its start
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
}

// another strip's sweep, posted with this page's token: it waits for an
// answer nobody gives (up to 30 s), holding the queue's head
const BLOCK = '(async()=>{await api("/api/strips",form({name:"zz-block"}));return (await post("/api/tasks",{strip:"zz-block",kind:"share",name:"blk",' +
  'window:{x:5000,y:5000,w:2000,h:1000,ppi:1000,bin:0},focus:{sweep:[-500,0,500],crop:{x:5000,y:5000,w:2000,h:500}},frames:[],then:"wait"})).id})()';

async function batch(out) {
  await previewEnd();
  await ev("startMs=200");
  // a sweep held (its crops do not come: the hold file), then Stop: its
  // frame to retry
  writeFileSync(hold, "");
  await pick(1);
  await key("Enter");
  await until('task && task.state === "waiting" && !document.getElementById("stop").disabled', "sweep waiting", 30000);
  out.stopOn = await ev('[document.getElementById("stop").disabled,stateOf(frame(1))]');
  await ev('document.getElementById("stop").click()');
  await until(markIs(1, "retry"), "frame 1 to retry", 30000);
  out.stopped = await ev('[...tk.values()].filter(j=>j.kind==="share").map(j=>[j.state,j.reason])');
  rmSync(hold);
  // a saved focus from here on: windows carry it (no crops)
  await ev('api(S("strip.focus"),{method:"PUT",body:"offset = -300\\nscale = 1729\\n"})');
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
  out.files = await ev('api(S("files")).then(l=>l.map(f=>f.name))');
  out.ledger = await ev('get("/api/ledger")');
}

async function fail(out) {
  await previewEnd();
  await ev('api(S("strip.focus"),{method:"PUT",body:"offset = 0\\nscale = 1729\\n"})');
  // frame 1 alone (the window holds 1 and 2: 2 skipped)
  await ev("startMs=200");
  for (const n of [2, 3, 4, 5]) {
    await pick(n);
    await key("x");
  }
  await pick(1);
  await key("Enter");
  // the window lost for good: said, nothing wedged, no rescan for it
  await until('[...tk.values()].some(j=>j.kind==="share"&&j.closed)', "window task ended", 90000);
  await ev("landQ");
  await until('document.getElementById("fbad").textContent', "the lost window said", 60000);
  await sleep(500);
  out.bad = await ev('document.getElementById("fbad").textContent');
  out.landedFail = await ev("landed.slice()");
  out.restarted = await ev('!document.getElementById("toast").hidden || !!startT || [...tk.values()].filter(j=>j.kind==="share").length > 1');
  out.name = await ev('[...tk.values()].find(j=>j.kind==="share").name');
  // a window landing after it (here the same one, now through) lands
  await ev('fetch("/_proxy/open")');
  await ev("land(" + JSON.stringify(out.name) + ")");
  await ev("landQ");
  out.landed = await ev("landed.slice()");
  out.badAfter = await ev('document.getElementById("fbad").textContent');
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
  // tab A sends frame 1: its sweep waits (the crops held)
  writeFileSync(hold, "");
  await ev("startMs=200");
  await pick(1);
  await key("Enter");
  await until('task && task.state === "waiting"', "sweep waiting", 30000);
  // tab B (another device): a viewer; every request it makes recorded
  const b = await tab();
  await cdp("Network.enable", {}, b);
  await cdp("Page.navigate", { url: url + "#s=" + out.strip }, b);
  await until('typeof tk === "object" && !ctl() && document.querySelectorAll("#jobs tr").length > 1', "viewer", 30000, b);
  await until('/waiting/.test(document.getElementById("jobs").textContent)', "viewer's queue", 20000, b);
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
  await ev('window.stripPrints=0;{const p=W.postMessage.bind(W);W.postMessage=m=>{if(m.op==="stripPrint")stripPrints++;p(m)}}');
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
  out.lines = await ev(fileText("files/strip.raw.txt") + '.then(t=>+String(t).match(/^lines=(\\d+)$/m)[1])');
  out.invAfter = await ev('document.getElementById("inv").disabled');
  await until(invOn + ' && inv.key.endsWith("|end")', "inverted at the end", 30000);
  out.stripPrints = await ev("stripPrints");
  out.inverted = await ev(barNow);
  await ev('document.getElementById("inv").click()');
  await until(invOff, "plain again");
  out.plain = await ev(barNow);
  await ev('document.getElementById("inv").click()');
  await until(invOn, "inverted again", 30000);
  await ev('document.getElementById("inv").click()');
  await until(invOff, "plain once more");
  out.back = await ev(barNow);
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
const share1 = '[...tk.values()].find(j=>j.kind==="share")';
async function mapCheck(out, button, cell = "0", ends = 0) {
  await ev("startMs=1e9");
  await previewEnd();
  // the seed: frame 1's window as the page plans it, its centre cell
  out.seed = await ev('(async()=>{await planFor([1]);await ft("focusmapUse",fmHolder,0,0);' +
    'const t=(await ft("tasks",cur,"share",null))[0];' +
    'await api("/api/focusmap",{method:"PUT",body:fmHolder+" "+t.bucket+" "+t.block+" "+(' + cell + ')+" 3 20261101\\n"});' +
    'fm.ok=0;await mapBoot();return {bucket:t.bucket,block:t.block,step:t.step,cell:(' + cell + ')}})()');
  await onlyFrame1();
  await until(share1, "check posted", 30000);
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

async function noholder(out) {
  await cdp("Page.navigate", { url }, sid);
  await until('document.querySelectorAll("#res .res").length === 6', "landing");
  await ev('(()=>{const h=document.getElementById("hid");h.value="";h.dispatchEvent(new Event("change"))})()');
  out.before = await ev('api("/api/strips").then(l=>l.length)');
  await ev('document.getElementById("scan").click()');
  await until('/holder id/.test(document.getElementById("st").textContent)', "refused");
  out.said = await ev('document.getElementById("st").textContent');
  out.after = await ev('api("/api/strips").then(l=>l.length)');
  out.hash = await ev("location.hash");
}

try { main: {
  await connect();
  sid = await tab();
  await cdp("Browser.setDownloadBehavior", { behavior: "allow", downloadPath: dl,
                                             eventsEnabled: true });
  const out = {};
  if (mode !== "noholder") await scan(out);
  await ({ full, replay, batch, fail, viewer, again, live, noholder, mapok, mapsweep, mapanyway, mapsweep2, mapsweepn, mapedge, edge })[mode](out);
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
