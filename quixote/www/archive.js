// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
// Archive mode (notes/specs/2026-11-14-archive-mode-design.md): the
// landing card and its B/W | Colour toggle (decisions 3, 9), the archive
// strip; the review hands an archive strip over (arcRun: the estimate,
// the block sweeps, one task per frame, the detach); the progress view,
// Stop archive and the failed frames again. Loaded after review.js; uses
// index.html's and review.js's globals ($, ft, api, post, form, ls, ss,
// st, ems, ctl, redo, today, tok, cur, info, frames, F, get, mapPut,
// fmSay, ymd, fmHolder, W).
const ARC = { bw: { ppi: 6300, bin: 1 }, colour: { ppi: 3150, bin: 2 } };
// Sancho writes no scan file: archive waits for the page's DNG writer
// (notes/specs/2026-11-17-one-scan-path-design.md); the card is off and
// an archive strip's review posts nothing
const ARC_OFF = "archive needs the page's DNG writer — coming with one-scan-path";
let arcOn = false,
  arcFilm = "",
  // the strip whose review line says the job is posted (kept over the
  // progress lines that follow); a rescan waiting for its review
  arcHeld = "",
  arcPend = null;
const arcCards = () => document.querySelectorAll("#landing .card");
const arcSleep = (ms) => new Promise((r) => setTimeout(r, ms));
// the toggle, made once under the cards (index.html stays small)
function arcPanel() {
  let p = $("arcf");
  if (p) return p;
  p = document.createElement("div");
  p.id = "arcf";
  p.className = "row";
  p.hidden = true;
  for (const f of ["bw", "colour"]) {
    const l = document.createElement("label"),
      r = document.createElement("input");
    r.type = "radio";
    r.name = "film";
    r.value = f;
    r.onchange = () => arcPick(f);
    l.append(r, " " + (f === "bw" ? "B/W" : "Colour") + " · " + ARC[f].ppi + " ppi");
    p.append(l);
  }
  arcCards()[1].parentElement.after(p);
  return p;
}
function arcPick(f) {
  arcFilm = f;
  for (const r of arcPanel().querySelectorAll("input")) r.checked = r.value === f;
  arcGate();
}
// SCAN waits for the toggle in archive mode: the gate is output.js's one
// writer of #scan.disabled (plan Decision 12)
function arcGate() {
  outGate();
}
function arcMode(on) {
  arcOn = on;
  const [q, a] = arcCards();
  q.setAttribute("aria-pressed", String(!on));
  a.setAttribute("aria-pressed", String(on));
  $("res").closest("section").hidden = on;
  arcPanel().hidden = !on;
  $("crumb").textContent = on ? "scan to archive" : "quick scan";
  if (on && !arcFilm) arcPreset();
  arcGate();
}
// decision 9: the emulsion presets the toggle (b/w emulsions B/W, the
// rest Colour); a pick by hand stands until the emulsion changes again
function arcPreset() {
  const e = ems.find((x) => x.id === $("em").value);
  if (e) arcPick(e.mode === "bw" ? "bw" : "colour");
}
// SCAN in archive mode: an archive strip (film and holder id in
// strip.scan), its preview, the review
async function arcScan() {
  $("scan").disabled = true;
  try {
    if (!ctl()) throw new Error("another device controls the scanner (Take over)");
    const t = (await api("/api/tasks")).tasks.find((x) => /running|waiting/.test(x.state));
    if (t) throw new Error("the scanner is busy: " + t.kind + " " + t.strip);
    const hid = $("hid").value.trim();
    if (!/^[A-Za-z0-9._-]{1,31}$/.test(hid))
      throw new Error("pick the holder id (the focus map needs it)");
    ls("hid", hid);
    const l = await api("/api/strips");
    let c = 0;
    while (l.some((x) => x.name === today() + "_" + String.fromCharCode(97 + c))) c++;
    const name = today() + "_" + String.fromCharCode(97 + (c % 26));
    await api("/api/strips", form({ name, type: "archive", ppi: ARC[arcFilm].ppi,
      holder: $("holder").value, emulsion: $("em").value, film: arcFilm, hid }));
    await api("/api/strips/" + name + "/strip.focus", { method: "PUT", body: "holder = " + hid + "\n" });
    cur = name;
    await redo(name, "strip");
    await post("/api/tasks", { strip: name, kind: "preview", name: "strip", then: "wait" });
    location.hash = "s=" + encodeURIComponent(name);
  } catch (e) {
    st(e.message, 1);
  } finally {
    arcGate();
  }
}
(() => {
  const quick = $("scan").onclick;
  $("scan").onclick = (e) => (arcOn ? arcScan() : quick(e));
  const [q, a] = arcCards();
  q.onclick = () => arcMode(false);
  a.disabled = true;
  a.querySelector("small").textContent = ARC_OFF;
  $("em").addEventListener("change", () => arcOn && arcPreset());
  // the landing's crumb (route() writes "quick scan" after a hash change)
  addEventListener("hashchange", () =>
    setTimeout(() => arcOn && !location.hash && ($("crumb").textContent = "scan to archive")),
  );
})();

// ------------------------------------------------- the flow (review)
// the review's status line; a line held (arcHeld) stays over the
// progress lines that are not errors
const arcSt = st;
st = (m, err) => {
  if (!err && arcHeld && arcHeld === cur && location.hash.startsWith("#s=")) return;
  arcSt(m, err);
};
const arcSay = (m, err) => arcSt(m, err);
// the block sweeps are this file's to answer (review.js's answer() is
// for the window tasks it posted)
{
  const answer0 = answer;
  answer = (j) => (j.kind === "focus" ? undefined : answer0(j));
}
// the estimate (decision 7) and Go / Cancel -> true / false (leaving the
// review: false)
function arcAsk(sw) {
  return new Promise((done) => {
    const q = document.createElement("div"),
      go = document.createElement("button"),
      no = document.createElement("button"),
      min = (s) => Math.max(1, Math.round(s / 60));
    q.id = "arcq";
    q.className = "row";
    q.textContent = sw.sweeps.length + " blocks to measure, ~" + min(sw.sweep_s) +
      " min; scan ~" + min(sw.scan_s) + " min ";
    go.id = "arcgo";
    go.textContent = "Go";
    no.id = "arcno";
    no.textContent = "Cancel";
    const end = (v) => (removeEventListener("hashchange", off), q.remove(), done(v)),
      off = () => end(false);
    go.onclick = () => end(true);
    no.onclick = () => end(false);
    addEventListener("hashchange", off);
    q.append(go, no);
    $("rst").before(q);
  });
}
// the snapshot's line of task id
const arcTask = async (id) => (await api("/api/tasks")).tasks.find((t) => t.id === id);
// one block's sweep: the focus task posted, its crops scored as they come,
// the decision; a peak into the map and the answer (the task ends done);
// a follow-up sweep while it fits; no peak: the task deleted, the cell
// stays empty
async function arcSweep(s, b, P, bucket) {
  await redo(s, b.task.name);
  const o = await post("/api/tasks", b.task),
    // its crops pulled into this browser (stream.js), s's whatever strip
    // the review shows meanwhile
    td = SD.open({ strip: s, name: b.task.name, id: o.id, live: 1, keep: false });
  try {
    await arcSweep1(s, b, P, bucket, o, td);
  } finally {
    SD.drop(td);
  }
}
async function arcSweep1(s, b, P, bucket, o, td) {
  let scored = 0,
    offs = b.task.focus.sweep.slice();
  await ft("sweepReset");
  for (;;) {
    const t = await arcTask(o.id);
    if (!t || /failed|stopped/.test(t.state))
      throw new Error("block " + b.block + ": " + (t ? t.reason : "gone"));
    if (t.state === "done") return;
    if (t.state !== "waiting" || t.crops <= scored) {
      await arcSleep(300);
      continue;
    }
    for (; scored < t.crops; scored++) {
      const p = await td.part(scored + 1),
        cal = p && p.cal();
      if (!cal) throw new Error(b.task.name + ": crop " + (scored + 1) + ": " + (td.why || "no data"));
      await ft("sweepAdd", offs[scored], p.raw, cal, metaOf(p.head), p.faul);
    }
    const d = await ft("sweepDecide", 5, P.ppi, P.bin),
      at = "/api/tasks/" + o.id + "/focus";
    if (d.offset != null) {
      await mapPut(await ft("focusmapSweep", bucket, b.block, d.offset, ymd()));
      await api(at, { method: "PUT", body: JSON.stringify({ offset: d.offset }) });
      continue;
    }
    if (d.sweep && scored + d.sweep.length <= 8) {
      offs = offs.concat(d.sweep);
      await api(at, { method: "PUT", body: JSON.stringify({ sweep: d.sweep }) });
      continue;
    }
    await api("/api/tasks/" + o.id, { method: "DELETE" });
    fmSay("block " + b.block + ": no focus peak: its cell stays empty");
    return;
  }
}
// decision 7 then 4: sweeps, the tasks, all accepted or none, the detach
// (only: the frame numbers to archive, else all). Bound to strip s: its
// job text taken at the start and loaded again before the tasks; the
// review gone to another strip: abandoned, nothing posted
async function arcRun(s, info, only) {
  const film = info.film,
    P = ARC[film],
    gone = () => arcSt("archive of " + s + " abandoned (the review left it): nothing posted", 1);
  arcHeld = "";
  if (ARC_OFF) return arcSay(ARC_OFF, 1);
  if (!P) return arcSay("archive: strip.scan has no film", 1);
  try {
    const job = await ft("jobText");
    await ft.on(W, "planLoad", job);
    await ft("focusmapUse", fmHolder, 0, 1);
    const sw = await ft("archiveSweeps", s, film, only || null);
    if (sw.sweeps.length && !(await arcAsk(sw)))
      return s === cur && arcSay("archive cancelled: nothing posted");
    for (const [i, b] of sw.sweeps.entries()) {
      if (s !== cur) return gone();
      arcSay("measuring block " + b.block + " (" + (i + 1) + "/" + sw.sweeps.length + ") …");
      await arcSweep(s, b, P, sw.bucket);
    }
    if (s !== cur) return gone();
    await ft.on(W, "planLoad", job);
    const r = await ft("archiveTasks", s, film, only || null);
    for (const n of r.none) fmSay("frame " + n.frame + ": " + n.why + ": not archived");
    for (const t of r.tasks)
      if (t.curl)
        fmSay("frame " + t.frame + ": the film looks curled (cells " + t.curl + " steps apart, more than DOF95/2): the median is used");
    const c = await ft("focusCalibration", P.ppi, P.bin);
    if (c.warn) fmSay("focus calibration required at " + c.bucket);
    if (s !== cur) return gone();
    const posted = [];
    try {
      for (const t of r.tasks) {
        await redo(s, t.task.name);
        posted.push((await post("/api/tasks", t.task)).id);
      }
    } catch (e) {
      for (const id of posted) await api("/api/tasks/" + id, { method: "DELETE" }).catch(() => {});
      return arcSay("archive not posted: " + e.message, 1);
    }
    if (!posted.length) return arcSay("archive: no frame to post", 1);
    await api("/api/session/detach", { method: "POST" });
    // the session is let go (the job is no one's): this page watches
    tok = "";
    ss("tok", "");
    outSession();                       // rows and SCAN follow the viewer state
    $("vw").hidden = false;
    watchQ();
    arcSay("Archiving " + posted.length + " frames: you can close this page.");
    arcHeld = s;
    arcTick();
  } catch (e) {
    arcSay("archive: " + e.message, 1);
  }
}

// ------------------------------------------------- the progress view
// "Archive <strip>: frame 3 of 6 scanning, 2 done, 1 failed (reason)":
// whenever the snapshot holds archive tasks (Progress and status when
// the page reopens), with Stop archive for a detached job
function arcLine(q) {
  const a = q.tasks.filter((t) => t.kind === "archive");
  if (!a.length) return null;
  const s = a[a.length - 1].strip,
    mine = a.filter((t) => t.strip === s),
    run = mine.find((t) => t.state === "running"),
    n = (w) => mine.filter((t) => t.state === w).length,
    bad = mine.filter((t) => /failed|stopped/.test(t.state));
  let l = "Archive " + s + ": ";
  l += run
    ? "frame " + run.frames[0] + " of " + mine.length + " scanning"
    : "frame " + mine.length + " of " + mine.length + (n("queued") ? " queued" : " ended");
  l += ", " + n("done") + " done";
  // a done frame's note: its DNG saved under a free name (03_2.dng)
  const saved = mine.filter((t) => t.state === "done" && t.reason).map((t) => t.reason);
  if (saved.length) l += " (" + saved.join(", ") + ")";
  if (bad.length) l += ", " + bad.length + " failed (" + (bad[0].reason || bad[0].state) + ")";
  return { line: l, strip: s, left: n("queued") + (run ? 1 : 0), bad };
}
async function arcTick() {
  if (location.hash && !location.hash.startsWith("#s=")) return;
  let q;
  try {
    q = await api("/api/tasks");
  } catch (e) {
    return;
  }
  const v = arcLine(q),
    at = (location.hash && $("rst")) || $("st");
  let box = $("arcv");
  if (!v) return box && box.remove();
  if (!box) {
    box = document.createElement("div");
    box.id = "arcv";
    box.className = "note";
  }
  if (box.previousElementSibling !== at) at.after(box);
  box.textContent = v.line;
  if (q.detached && v.left) {
    const b = document.createElement("button");
    b.id = "arcstop";
    b.className = "stop";
    b.textContent = "Stop archive";
    b.onclick = () => arcStop(v);
    box.append(" ", b);
  }
  if (!q.detached && !v.left && v.bad.length && ctl()) {
    const b = document.createElement("button");
    b.id = "arcre";
    b.textContent = "Archive failed frames again";
    b.onclick = () => arcAgain(v.strip, v.bad.map((t) => t.frames[0]));
    box.append(" ", b);
  }
}
// the failed frames again: on their strip's review, once it has loaded
function arcAgain(s, ns) {
  const h = "#s=" + encodeURIComponent(s);
  if (location.hash === h && cur === s && frames.length) return arcRun(s, info, ns);
  arcPend = { s, ns };
  location.hash = h;
}
// Stop archive: control of the detached job without ending it (spec gap
// 8: ?attach=1), then its queued and running tasks stopped
async function arcStop(v) {
  if (!confirm("Stop the archive job: " + v.left + " frames left?")) return;
  const r = await fetch("/api/session?attach=1", { method: "POST", headers: H() }),
    j = await r.json().catch(() => ({}));
  if (!r.ok) return st("stop: " + (j.error || r.status), 1);
  tok = j.token;
  epoch = j.epoch;
  ss("tok", tok);
  outSession();                       // the controller again: rows and SCAN
  $("vw").hidden = true;
  watchQ();
  try {
    await api("/api/tasks?state=queued", { method: "DELETE" });
    for (const t of (await api("/api/tasks")).tasks)
      if (t.kind === "archive" && t.state === "running") await api("/api/tasks/" + t.id, { method: "DELETE" });
  } catch (e) {
    st("stop: " + e.message, 1);
  }
  arcHeld = "";
  booted = null;
  route();
}
// Take over during a detached job ends it: asked here, once (archive spec,
// a job that outlives the page); review.js's own ask is then answered yes
// (it asks before its first await, so confirm is back right after the call)
(() => {
  const b = $("tko"),
    on = b.onclick;
  b.onclick = async (e) => {
    const q = await api("/api/tasks").catch(() => null),
      v = q && q.detached && arcLine(q);
    if (!v) return on && on.call(b, e);
    if (!confirm("Take over the scanner? This ends the archive job: " + v.left + " frames left."))
      return;
    const ask = window.confirm;
    window.confirm = () => true;
    try {
      return on && on.call(b, e);
    } finally {
      window.confirm = ask;
    }
  };
})();
// review.js's hook: a strip's review opened (its info read)
async function arcEnter(s, i) {
  if (arcHeld !== s) arcHeld = "";
  arcTick();
  if (!arcPend || arcPend.s !== s) return;
  const p = arcPend;
  arcPend = null;
  for (let k = 0; k < 300 && cur === s && (!frames.length || pvOpen()); k++) await arcSleep(100);
  if (cur === s && frames.length) arcRun(s, i, p.ns);
}
setInterval(arcTick, 2000);
