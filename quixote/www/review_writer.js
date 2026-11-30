// SPDX-License-Identifier: GPL-2.0-or-later
// Each frame's files (DNG, JPEG, thumb) written as its window scans.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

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
