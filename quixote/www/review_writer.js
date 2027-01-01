// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const writersByWindowTask = new Map(),
  lastWordByFrame = new Map(),
  whiteSaidByFrame = new Map();
function wrSay(n, m, bad, scanIdOrUndefined) {
  scanLogMessage("writer", m, scanIdOrUndefined, bad);
  lastWordByFrame.set(n, [m, bad]);
  wrShow();
}
async function whiteOfFreshScan(q, cal, head) {
  const frames = [...q.todo];
  for (const n of frames) whiteSaidByFrame.delete(n);
  try {
    const said = await ft("whiteCheck", cal, head || "");
    if (!said) return;
    scanLog(q.s, "scan.white_clipped", { frames, said }, [scanLogTaskOf(q.boot, q.id).line]);
    if (openScanId !== q.s) return;
    for (const n of frames) whiteSaidByFrame.set(n, said);
    wrShow();
  } catch (e) {
    logSay("white", "not checked: " + errText(e), q.s);
  }
}
const wrLog = (q, text) => logSay("writer", text, NO_SCAN_LOG);
const dngPath = (f) => "raw/" + f.base + ".dng",
  jpegPath = (f) => "out/" + f.base + ".jpg";
const wrFileSay = (q, f, topic, fields) => {
  const { line, focusChosenLine } = scanLogTaskOf(q.boot, q.id);
  scanLog(q.s, topic, { frame: f.n, ...fields }, [line, focusChosenLine]);
};
function wrShow() {
  const el = $("qsw");
  if (!el) return;
  const all = [...lastWordByFrame].flatMap(([n, word]) =>
    whiteSaidByFrame.has(n) ? [word, [whiteSaidByFrame.get(n), 1]] : [word]);
  for (const q of writersByWindowTask.values()) {
    const sp = q.td.spool,
      isFull = !!(sp && sp.full),
      mb = Math.round((sp ? sp.b : 0) / 1048576);
    if (isFull !== !!q.wasSpoolFull)
      wrLog(q, q.name + ": spool " + (isFull ? "full" : "draining") + " at " + mb + " MB, " + (q.wb || 0) + " bytes written");
    const isWaiting = isFull || (!!q.wasWaiting && sp.b * 2 >= sp.cap);
    if (isWaiting !== !!q.wasWaiting) scanLog(q.s, "writer.waiting", { full: isWaiting, mb });
    q.wasWaiting = isWaiting;
    q.wasSpoolFull = isFull;
    if (isFull) all.push(["saving is slower than the scanner: it waits", 0]);
  }
  el.textContent = all.map((x) => x[0]).join(" · ");
  el.classList.toggle("err", all.some((x) => x[1]));
}
SD.onspool = wrShow;
const dngText = (s, number, kv) =>
  ft("dngText", { holder: holderOf(), ppi: kv.ppi || "", bin: kv.bin || "", scan: s, emulsion: scanStockId(), frame: number },
    localClock());
const jpegOn = () => !!openScan && openScan.jpeg && canDevelop !== false;
let thumbLongSidePxAsked = null;
const thumbLongSidePx = () => (thumbLongSidePxAsked = thumbLongSidePxAsked || ft("thumbPx"));
const errText = (e) => (e && e.message) || String(e);
const savingWhy = (e) => textForUser(e, "saving failed: scan it again");
const wrAsk = (call, input) => ft("writer", call, JSON.stringify(input));
const wrFramesNow = (q) =>
  q.fs.map((f) => ({ n: f.n, dng_done: f.dng && f.dng.done ? 1 : 0, done: f.done, dead: f.dead }));
const writerFinishedByKey = new Map(),
  wrKey = (name, boot, id) => name + "@" + taskKey(boot, id);
let keepSpoolsForTests = 0;
function wrFollow(s, name, id, frs, td, boot = lastQ.boot || 0) {
  const k = wrKey(name, boot, id);
  if (writersByWindowTask.has(k) || !ctl()) return;
  const was = framesWrittenByTask.get(taskKey(boot, id)) || new Set(),
    todo = frs.filter((n) => !was.has(n));
  if (!todo.length) return;
  const q = { s, name, id, boot, k, td, p: null, dir: null, fs: [], dead: 0, begun: 0, chain: Promise.resolve(),
              blks: [], at: 0, last: 0, ended: 0, draining: 0, halt: 0,
              wb: 0, t0: 0, fin: null, n: todo.length, todo, short: 0, chunkBytes: 0 };
  writerFinishedByKey.set(k, new Promise((y) => (q.fin = y)));
  writersByWindowTask.set(k, q);
  addButtonShow();
  const run = (f) => {
    q.chain = q.chain
      .then(() => (q.dead ? null : f()))
      .catch((e) => wrFail(q, savingWhy(e), e));
  };
  const holdTheWindowsPartPastADropThatEmptiesTdParts = () => {
    if (!q.p) q.p = td.parts[0];
  };
  const drain = async () => {
    try {
      holdTheWindowsPartPastADropThatEmptiesTdParts();
      if (q.blks.length && !q.begun) await wrBegin(q, q.p);
      if (!q.t0) q.t0 = Date.now();
      while (!q.dead && !q.halt && q.blks.length) {
        const b = q.blks[0],
          chunkCopyNotView = b.slice(q.at, q.at + q.chunkBytes);
        q.at += chunkCopyNotView.length;
        await wrFeed(q, chunkCopyNotView);
        q.wb += chunkCopyNotView.length;
        if (q.at < b.length) continue;
        q.blks.shift();
        q.at = 0;
        SD.ret(td, b.length);
      }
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
  td.onEachInTurnWithReplay((e) => {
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
      const said = { said: e.m, stop_pressed: !!(stripTasksById.get(id) || {}).stopPressed };
      q.halt = 1;
      q.blks = [];
      q.chain = q.chain
        .then(() => wrAsk("fail", said))
        .then(
          (fail) => {
            q.short = fail.short;
            return wrFail(q, fail.why);
          },
          (err) => wrFail(q, savingWhy(err), err),
        );
    }
  });
  SD.feed(td, 1);
}
async function letGoIfWriterDied(q, f) {
  if (!q.dead) return 0;
  await wrLetGo(f);
  return 1;
}
async function wrLetGo(f) {
  for (const [x, op] of [[f.dng, "dngAbort"], [f.jpg, "jpegAbort"]]) {
    if (!x) continue;
    if (x.h) await ft(op, x.h).catch(() => {});
    x.h = 0;
    if (x.sink) x.isRemoved = await x.sink.abort();
  }
}
async function wrBegin(q, p) {
  q.begun = 1;
  const cal = p.cal();
  if (!cal) throw new Error("the scanner sent no calibration: scan again");
  q.chunkBytes = (await wrAsk("chunk", { line_bytes: p.lineBytes })).bytes;
  dmaxFromFreshScan(cal, p.head, q.s);
  const fr = await windowFrames(q.name),
    ks = keysOf(q.name, q.id) || (await ft("scanKeys", fr, pxOf(fr[0]), p.head)),
    mt = (await partHeaderOrStandard(p.head)) + ks;
  q.dir = await scanDirs(q.s);
  const was = framesWrittenByTask.get(taskKey(q.boot, q.id)) || new Set();
  q.todo = await wrAsk("todo", { frames: q.todo, written: [...was] });
  q.n = q.todo.length;
  whiteOfFreshScan(q, cal, p.head);
  const frameBeingWritten = (n) => ({ n, base: "", dng: null, isNamed: false, jpg: null, heightRows: 0, done: 0, dead: 0, why: "", recipe: null });
  try {
    await framesNumberBeforeTheirFilesAreMade(q, q.todo);
  } catch (e) {
    q.fs = q.todo.map(frameBeingWritten);
    throw e;
  }
  if (q.dead) return;
  const jpg = jpegOn();
  if (jpg) await pvHeld(q.s);
  for (const n of q.todo) {
    if (q.dead) return;
    const f = { ...frameBeingWritten(n), jpegOnlyFromWholeDng: jpg && dustOf(n) };
    q.fs.push(f);
    const number = frameNumberOrNull(n);
    if (number === null) throw new Error(NUMBER_NOT_SAVED);
    f.number = number;
    f.base = await frameBase(q.dir, number, jpg);
    const t = await dngText(q.s, number, p.kv),
      d = await ft("dngBegin", n, cal, mt, p.faul, t.description, t.date);
    f.dng = { h: d.handle, sink: null, done: 0 };
    if (await letGoIfWriterDied(q, f)) return;
    f.dng.sink = await fileSink(q.dir.raw, f.base + ".dng", q.s);
    if (await letGoIfWriterDied(q, f)) return;
    wrFileSay(q, f, "file.opened", { file: dngPath(f) });
    await f.dng.sink.put(new Uint8Array(d.head));
    if (jpg && !f.jpegOnlyFromWholeDng) {
      const nr = nrOf(n),
        rec = ft("scanOut", { base: f.base, libft: libftVersion, emulsion: film ? film.emulsion : openScan.emulsion,
                              paper: paperOf(n), cmyd: kOf(n), tone: toneOf(n), rotate: turnOf(n), detail: nr });
      await ft("detail", n, nr);
      f.recipe = await rec;
      const r = await ft("jpegBegin", n, cal, mt, p.faul, await thumbLongSidePx());
      f.recipe.paper = r.paper;
      f.jpg = { h: r.handle, sink: null, done: 0, out: null };
      if (await letGoIfWriterDied(q, f)) return;
      f.jpg.sink = await fileSink(q.dir.out, f.base + ".jpg", q.s);
      if (await letGoIfWriterDied(q, f)) return;
      wrFileSay(q, f, "file.opened", { file: jpegPath(f) });
      await f.jpg.sink.put(new Uint8Array(r.jpg));
    }
    wrLog(q, frameSaid(n) + ": open " + q.s + "/raw/" + f.base + ".dng" +
      (f.jpg ? " + out/" + f.base + ".jpg" : ""));
    wrSay(n, frameSaid(n) + ": saving 0 %");
  }
}
async function wrFeed(q, b) {
  const open = q.fs.filter((f) => !f.dead && f.dng && (f.dng.h || (f.jpg && f.jpg.h)));
  if (!open.length) return;
  const ds = open.filter((f) => f.dng.h),
    js = open.filter((f) => f.jpg && f.jpg.h),
    r = await ft("feed", ds.map((f) => f.dng.h), js.map((f) => f.jpg.h), b);
  for (const f of open) {
    if (f.dead) continue;
    const di = ds.indexOf(f),
      ji = js.indexOf(f);
    if (di >= 0)
      try {
        const d = r.dng[di];
        if (d.err) throw engineRefusal("feed", d.err, undefined, q.s);
        f.heightRows = Math.max(f.heightRows, d.left);
        if (d.bytes.length) await f.dng.sink.put(d.bytes);
        if (!d.left) await wrDngClose(q, f);
      } catch (e) {
        await wrDrop(q, f, savingWhy(e), e);
        continue;
      }
    if (ji >= 0 && f.jpg.h)
      try {
        const o = r.jpeg[ji];
        if (o.err) throw engineRefusal("feed", o.err, undefined, q.s);
        if (o.jpg.length) await f.jpg.sink.put(o.jpg);
        if (!o.left) await wrJpegClose(q, f);
      } catch (e) {
        await wrJpegDrop(q, f, errText(e), e);
      }
    if (f.dng.done && !(f.jpg && f.jpg.h)) wrDone(q, f);
    else if (!f.dng.done)
      wrSay(f.n, frameSaid(f.n) + ": saving " +
        Math.floor((100 * (f.heightRows - r.dng[di].left)) / f.heightRows) + " %");
  }
}
async function wrDngClose(q, f) {
  const h = f.dng.h;
  f.dng.h = 0;
  const d = await ft("dngEnd", h);
  if (d.bytes !== f.dng.sink.bytes) {
    logSay("writer", f.base + ".dng: " + f.dng.sink.bytes + " bytes written, engine gave " + d.bytes, q.s);
    throw new Error("not saved completely: scan it again");
  }
  wrLog(q, frameSaid(f.n) + ": closed " + q.s + "/raw/" + f.base + ".dng " + d.bytes +
    " bytes " + d.columns + "x" + d.rows + " sha256=" + d.sha256);
  const note = copyNoteOrNull(q.s, f.n, taskKey(q.boot, q.id)),
    unnamed = note ? note.unnamed : [];
  if (note) copyNoteKeep(q.s, f.n, { ...note, unnamed: [...unnamed, dngPath(f)] });
  await f.dng.sink.close();
  f.dng.done = 1;
  wrFileSay(q, f, "file.closed", { file: dngPath(f), bytes: d.bytes, columns: d.columns, rows: d.rows, sha256: d.sha256 });
  if (!openScan || openScanId !== q.s) return;
  const wasScannedBeforeItWasUndecided = dec[f.n] === "pending";
  if (wasScannedBeforeItWasUndecided) dec[f.n] = "confirmed";
  const ch = scanChange({ op: "raw", n: f.n, number: f.number, base: f.base, bytes: d.bytes, sha256: d.sha256,
                          columns: d.columns, rows: d.rows, task: q.id, boot: q.boot });
  recordFrameWrittenByTask(taskKey(q.boot, q.id), f.n);
  f.isNamed = deleteTheOlderFilesOnceScanJsonNamesTheNew(q, ch, dngPath(f), unnamed).then((isNamed) => {
    if (isNamed && note) localStorage.removeItem(copyNoteKey(q.s, f.n));
    return isNamed;
  });
}
async function deleteTheOlderFilesOnceScanJsonNamesTheNew(q, change, file, unnamed = []) {
  const [changed] = await Promise.all([change, scanSave()]);
  const scan = await scanOnTheDisk(q.s, q.dir.library).catch(() => null);
  if (!changed || !scan || !pathsScanJsonNames(scan).includes(file) || !ctl()) return false;
  await deleteWhatScanJsonDoesNotName(q.dir, scan, [...changed.gone, ...unnamed]);
  return true;
}
async function wrJpegClose(q, f) {
  const x = f.jpg,
    h = x.h;
  x.h = 0;
  const r = await ft("jpegEnd", h);
  await x.sink.put(new Uint8Array(r.jpg));
  await x.sink.close();
  x.done = 1;
  try {
    if (!r.thumb) throw new Error("engine returned no thumb");
    await libWrite(q.dir.thumbs, f.base + ".jpg", r.thumb);
  } catch (e) {
    await q.dir.thumbs.removeEntry(f.base + ".jpg").catch(() => {});
    const removed = await fileIsRemoved(q.dir.out, f.base + ".jpg");
    x.done = 0;
    x.dead = 1;
    wrLog(q, frameSaid(f.n) + ": thumb: " + libErr(e) + ": out/" + f.base + ".jpg removed");
    wrFileSay(q, f, "file.dropped", { file: jpegPath(f), bytes: x.sink.bytes, why: "thumb: " + libErr(e), removed });
    f.error = e;
    f.why = "its JPEG was not kept";
    return;
  }
  wrFileSay(q, f, "file.closed", { file: jpegPath(f), bytes: x.sink.bytes });
  x.out = f.recipe;
}
async function wrJpegDrop(q, f, why, errorOrUndefined) {
  const x = f.jpg;
  if (!x || x.done || x.dead) return;
  x.dead = 1;
  if (x.h) await ft("jpegAbort", x.h).catch(() => {});
  x.h = 0;
  if (!x.sink) return;
  const removed = await x.sink.abort();
  wrLog(q, frameSaid(f.n) + ": jpeg: " + why + ": out/" + f.base + ".jpg aborted");
  wrFileSay(q, f, "file.dropped", { file: jpegPath(f), bytes: x.sink.bytes, why, removed });
  f.error = errorOrUndefined;
  f.why = "its JPEG was not kept";
}
function wrDone(q, f) {
  if (f.done) return;
  f.done = 1;
  if (!framesWithDngInLibrary.includes(f.n)) framesWithDngInLibrary.push(f.n);
  framesWithDngInLibrary.sort((a, b) => a - b);
  rescan.delete(f.n);
  framesToRetry.delete(f.n);
  recordNoLongerFailed(f.n);
  scanning.delete(f.n);
  const out = f.jpg && f.jpg.done && f.jpg.out;
  if ((out || f.jpegOnlyFromWholeDng) && openScan && openScanId === q.s) {
    const outOfThisDngOrNull = out || null;
    deleteTheOlderFilesOnceScanJsonNamesTheNew(q, scanChange({ op: "out", n: f.n, out: outOfThisDngOrNull }), out ? jpegPath(f) : dngPath(f));
    if (!outMadeAsAsked(out, f.n)) outRender(q.s, f.n, !out);
  }
  wrLog(q, frameSaid(f.n) + ": done " + q.s + "/raw/" + f.base + ".dng" +
    (out ? " out/" + f.base + ".jpg thumbs/" + f.base + ".jpg" : ""));
  wrSay(f.n, frameSaid(f.n) + " saved" + (f.why ? "; " + f.why : ""), f.error || !!f.why, q.s);
  if (f.n === sel) stateCtrls(sel);
  drawMarks();
  jobs();
}
async function wrDrop(q, f, why, errorOrUndefined) {
  if (f.done || f.dead) return;
  f.dead = 1;
  const files = [f.dng, f.jpg].filter((x) => x && x.sink).map((x) => x.sink.file);
  const filesToDrop = [[f.dng, dngPath(f)], [f.jpg, jpegPath(f)]].filter(([x]) => x && x.sink && !x.dead);
  await wrLetGo(f);
  for (const [x, file] of filesToDrop) wrFileSay(q, f, "file.dropped", { file, bytes: x.sink.bytes, why, removed: x.isRemoved });
  if (files.length) scanFailed(q, f.n, why);
  framesToRetry.add(f.n);
  wrLog(q, frameSaid(f.n) + ": dropped: " + why + (files.length ? ": " + files.join(" ") : ""));
  f.droppedSaid = why + (files.length ? ": nothing kept" : "");
  wrSay(f.n, frameSaid(f.n) + ": " + f.droppedSaid, errorOrUndefined || 1, q.s);
  const now = { halted: q.halt, open: q.td.state === "open", frames_to_write: q.n, frames: wrFramesNow(q) };
  const stopLeftToSanchoWhenTheEngineCannotAnswer = { stop: false };
  if ((await wrAsk("stop", now).catch(() => stopLeftToSanchoWhenTheEngineCannotAnswer)).stop)
    api("/api/tasks/" + q.id, { method: "DELETE" }).catch(() => {});
}
async function numbersGiveBackAndSayAnew(q) {
  const givenBack = await numbersOfNothingKeptGiveBack(q);
  for (const { n, droppedSaid } of q.fs)
    if (droppedSaid && givenBack.includes(n) && openScanId === q.s) lastWordByFrame.set(n, [frameSaid(n) + ": " + droppedSaid, 1]);
  wrShow();
}
async function wrEnd(q) {
  if (q.dead) return;
  const acts = await wrAsk("end", { frames: wrFramesNow(q) });
  if (q.dead) return;
  q.dead = 1;
  for (const [i, f] of q.fs.entries()) {
    const a = acts[i];
    if (a.act === "drop") await wrDrop(q, f, a.why);
    else if (a.act === "keep_dng") {
      await wrJpegDrop(q, f, a.why);
      wrDone(q, f);
    }
  }
  const isEveryDngNamed = (await Promise.all(q.fs.map((f) => f.isNamed))).every(Boolean);
  await numbersGiveBackAndSayAnew(q);
  writersByWindowTask.delete(q.k);
  addButtonShow();
  SD.feed(q.td, 0);
  if (isEveryDngNamed && !keepSpoolsForTests) SD.remove(q.s, q.name);
  q.fin(q.fs.length ? 1 : 0);
  wrShow();
}
function stopWritersKeepingTheBrowsersCopies(why, isToStop = () => true) {
  return Promise.all([...writersByWindowTask.values()].filter(isToStop).map((q) => {
    const failed = wrFail(q, why);
    const isReadAnewWhenTheScanIsOpenedAgain = q.td.state === "done";
    if (isReadAnewWhenTheScanIsOpenedAgain) SD.drop(q.td);
    return failed.then(() => q.chain);
  }));
}
async function wrFail(q, why, errorOrUndefined) {
  if (q.dead) return;
  q.dead = 1;
  writersByWindowTask.delete(q.k);
  addButtonShow();
  SD.feed(q.td, 0);
  for (const f of q.fs) await wrDrop(q, f, why, errorOrUndefined);
  await numbersGiveBackAndSayAnew(q);
  const begun = q.fs.map((f) => f.n);
  try {
    const now = { short: q.short, todo: q.todo, begun, frames: await windowFrames(q.name), labels: frameLabels(), why },
      left = await wrAsk("not_written", now);
    for (const n of left.failed) scanFailed(q, n, why);
    if (left.say) wrSay(0, left.say, errorOrUndefined || 1, q.s);
  } catch (e) {
    wrSay(0, plainAfterLog("writer", e, "some frames were not saved: scan them again", q.s), 1, q.s);
  }
  q.fin(0);
  wrShow();
}
