// SPDX-License-Identifier: GPL-2.0-or-later
// The focus search: a window's sweep answered, its result checked
// against the window's own lines and kept.
// A part of the review screen: review.js lists the parts.
"use strict";

const offsetsOf = (j) =>
  j.body && j.body.focus.sweep ? j.body.focus.sweep.concat(j.more || []) : [];
// rule 7 (spec 2026-11-25): a searched window's own lines over its crop
// band are one more point at the focus it scanned at, at no extra pass:
// with the crops they give the peak, the curve's width and the band's
// in-focus score. Then the holder + bucket's history takes the result
// (PUT), the strip's record its refined focus, and a window off by more
// than DOF95/2 is said soft. Only a window followed from its start
// the crops scored so far into the engine (its search replays them):
// posted at once, the worker takes them in order
const replaySharp = (j) => ft("sweepReplay", j.sharp);
function afterFollow(j, td) {
  if (j.kind !== "share" || j.srv === "done" || j.src !== "search") return;
  if (!j.body || !j.body.focus.crop) return;
  const s = cur,
    win = j.body.window,
    crop = j.body.focus.crop;
  let seen = 0,
    bad = 0,
    part = null,
    band = null,
    got = 0,
    g = null;
  // the crop's band in the window's lines and pixels (qx_plan_band),
  // asked at once: the first lines wait for it
  const at = ft("searchBand", win.ppi, win.bin, win.x, win.y, crop.x, crop.y, crop.w, crop.h).catch((err) => {
    bad = 1;
    fmSay(what(j) + ": focus check after the scan: " + err.message);
  });
  // the check at the window's end (its band's lines: raw), off the
  // window's listener chain: its file writes go on meanwhile
  const check = async (raw) => {
    const px = +(part.kv.px || 0),
      lines = px ? raw.length / (px * 6) : 0;
    // the band's lines not all there (it reaches past the window):
    // no check, the search's result stored as found
    const r =
      lines < 16 || g.x0 >= px
        ? { sharp: null }
        : await ft(
            "regionSharp",
            raw,
            part.cal(),
            metaOf(part.head),
            part.faul,
            g.x0,
            Math.min(g.nx, px - g.x0),
          );
    // the crops replayed, the band checked against them (trusted: its
    // fit within 2 DOF95 of the search's peak, its score within half
    // and twice their best): the result, else the search's as found
    const f = await ft("searchCheck", win.ppi, win.bin, r.sharp, j.sharp, j.found, what(j));
    if (f.say) fmSay(f.say);
    const day = await ft("day", localClock());
    await mapPut(
      await ft("focusmapPeak", j.bucket, f.peak, f.crops, Math.abs(f.peak - j.scan), f.width || 0, f.top || 0, day),
    );
    if (j.frame)
      stripFocusPut(await ft("focusStripPut", j.frame, j.band, j.bucket, f.peak, f.top));
  };
  // (the stream waits for a listener's promise: the events stay in turn)
  td.on(async (e) => {
    if (s !== cur || bad || (e.p && e.p.crop)) return;
    if (e.ev === "lines") {
      if (!g) g = await at;
      if (!g) return;
      part = e.p;
      const len = e.b.length / e.n;
      // the lines of this batch inside y0 .. y0 + ny, into one buffer
      const from = Math.max(g.y0, seen),
        to = Math.min(g.y0 + g.ny, seen + e.n);
      if (to > from) {
        if (!band) band = new Uint8Array(g.ny * len);
        band.set(e.b.subarray((from - seen) * len, (to - seen) * len), got);
        got += (to - from) * len;
      }
      seen += e.n;
    } else if (e.ev === "end" && part && j.found) {
      const raw = band ? band.subarray(0, got) : new Uint8Array(0);
      band = null;
      check(raw).catch((err) => {
        bad = 1;
        fmSay(what(j) + ": focus check after the scan: " + err.message);
      });
    }
  });
}
// the strip's measured frames (spec 2026-11-25 rule 6): the engine's
// text, kept in the scan (scan.focus, scanSync)
function stripFocusPut(text) {
  if (!scan) return;
  scan.focus = text;
  scanSave();
}
// a window's focus as its frames used it (the scan's frames[].focus,
// spec 9): the offset, its scale (ppi x bin), where it came from
// (offset: the prior; search: the crops), the crops' offsets and the
// engine's scores (stats, which may come first)
function focusPut(j, o) {
  if (!scan) return;
  scanChange({ op: "focus", frames: j.frames, offset: o.offset, scale: o.scale, source: o.source,
               sweep: offsetsOf(j), stats: j.stats });
  scanSave();
}
// a sweep task waiting (spec: the page answers it): its new crops
// fetched and scored by the engine (ft's focus bracket, re-expressed),
// the answer sent: an offset (the window scans; then its frames' focus
// in the scan, with the scores), more crops, or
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
    win = b.window;
  try {
    await replaySharp(j);
    fz = j.sharp.slice();
    // each crop a part of the task's data (stream.js), whole once its
    // lines came
    const td = pull(j);
    for (let k = j.sharp.length + 1; k <= j.crops; k++) {
      // (a crop after the first: crop 1's calibration, stream.js)
      const p = td && (await td.part(k)),
        cal = p && p.cal();
      if (s !== cur) return;
      if (!cal)
        throw new Error(j.name + " crop " + k + ": " + ((td && td.why) || "no data"));
      const r = await ft("sweepAdd", offs[k - 1], p.raw, cal, metaOf(p.head), p.faul);
      j.sharp.push([offs[k - 1], r.sharp]);
      fz.push([offs[k - 1], r.sharp]);
      plot();
    }
    keep(j);
    const P = "/api/tasks/" + j.id + "/focus";
    // the focus search (spec 2026-11-25): the crops so far decide the
    // next crop, the focus, or none; never a question
    // (qx_plan_answer: the offset, half the DOF, the focus record and
    // the message with it)
    const d = await ft(
      "searchAnswer",
      win.ppi,
      win.bin,
      j.scan,
      j.width,
      j.reference,
      j.typical,
      j.lean,
      j.dof,
      what(j),
    );
    if (d.next != null) {
      j.more = j.more.concat([d.next]);
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify({ sweep: [d.next] }) });
    } else if (d.peak != null) {
      const offset = d.offset;
      j.found = { peak: d.peak, top: d.top, width: d.width, crops: d.crops };
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify({ offset }) });
      // this frame's result before the windows after it plan their prior
      // from it (rule 2); the window's own lines refine it (rule 7)
      if (j.frame)
        stripFocusPut(await ft("focusStripPut", j.frame, j.band, j.bucket, d.peak, d.top));
      j.answered = 1;
      fzAt = [offset, "", d.half];
      plot();
      st(d.say);
      stats(j, d.stats);
      focusPut(j, d.focus);
      await calibCheck(win, 0);
      // the windows held behind this search: their prior now
      while (qStale()) await qSync();
      enqueue(todoFrames());
    } else {
      j.nopeak = 1;
      stats(j, d.stats);
      await api("/api/tasks/" + j.id, { method: "DELETE" });
      st(d.say, 1);
      if (d.edge) await calibCheck(win, 1);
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
// spec 10: "focus calibration required at <scale>" (never blocks):
// edge, a sweep found no peak inside its reach (rule a); else the
// map's median at the bucket is past DOF95 (rule b)
async function calibCheck(win, edge) {
  const c = await ft("focusCalibration", win.ppi, win.bin),
    m = await ft("calibrationSaid", c, edge);
  if (m) fmSay(m);
}
// a task's scores (the engine's search stats): onto its frames'
// focus in the scan once they have one (focusPut takes them then; a
// window with no peak keeps none)
function stats(j, t) {
  j.stats = t || "";
  if (!scan) return;
  scanChange({ op: "stats", frames: j.frames, stats: j.stats });
  scanSave();
}
