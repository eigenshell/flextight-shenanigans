// SPDX-License-Identifier: GPL-2.0-or-later
// The focus search: a window's sweep answered, its result checked
// against the window's own lines and kept.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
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
const replaySharp = (j) =>
  Promise.all([ft("sweepReset"), ...j.sharp.map(([o, v]) => ft("sweepPoint", o, v == null ? NaN : v))]);
function afterFollow(j, td) {
  if (j.kind !== "share" || j.srv === "done" || j.src !== "search") return;
  if (!j.body || !j.body.focus.crop) return;
  const s = cur,
    win = j.body.window,
    crop = j.body.focus.crop,
    // um to the scan's lines and pixels (25400 um an inch); the colour
    // rows' alignment drops 12 / bin lines: a margin each side
    per = win.ppi / 25400,
    margin = Math.ceil(12 / win.bin) + 1,
    y0 = Math.max(0, Math.floor((crop.y - win.y) * per) - margin),
    ny = Math.ceil(crop.h * per) + 2 * margin,
    x0 = Math.max(0, Math.floor((crop.x - win.x) * per)),
    nx = Math.floor(crop.w * per);
  let seen = 0,
    bad = 0,
    part = null,
    band = null,
    got = 0;
  // the check at the window's end (its band's lines: raw), off the
  // window's listener chain: its file writes go on meanwhile
  const check = async (raw) => {
    const px = +(part.kv.px || 0),
      lines = px ? raw.length / (px * 6) : 0;
    // the band's lines not all there (it reaches past the window):
    // no check, the search's result stored as found
    const r =
      lines < 16 || x0 >= px
        ? { sharp: null }
        : await ft(
            "regionSharp",
            raw,
            part.cal(),
            metaOf(part.head),
            part.faul,
            x0,
            Math.min(nx, px - x0),
          );
    await replaySharp(j);
    const a =
      r.sharp == null
        ? { none: 1 }
        : await ft("searchAfter", win.ppi, win.bin, Math.round(j.found.peak), r.sharp);
    // the window's band unlike the crops (its score under half or over
    // twice their best), or a fit more than 2 DOF95 off the search's
    // own peak: it does not match them and says nothing: kept as found
    const best = Math.max(...j.sharp.map(([, v]) => v || 0)),
      trusted =
        !a.none &&
        a.off <= 2 * a.dof &&
        r.sharp >= best / 2 &&
        r.sharp <= best * 2;
    // the band's in-focus score (rule 3's reference next time): the
    // window's own, measured at the focus, when it was in focus;
    // soft, the fit's top
    const f = trusted
      ? { peak: a.peak, top: a.soft ? a.top : r.sharp, width: a.width || j.found.width, crops: j.found.crops }
      : j.found;
    if (trusted && a.soft)
      fmSay(
        what(j) +
          ": its focus was off by " +
          a.off +
          " steps (more than DOF95/2 = " +
          Math.round(a.dof / 2) +
          "): soft, rescan it",
      );
    await mapPut(
      await ft("focusmapPeak", j.bucket, f.peak, f.crops, Math.abs(f.peak - j.scan), f.width || 0, f.top || 0, ymd()),
    );
    if (j.frame)
      stripFocusPut(await ft("focusStripPut", j.frame, j.band, j.bucket, f.peak, f.top));
  };
  td.on((e) => {
    if (s !== cur || bad || (e.p && e.p.crop)) return;
    if (e.ev === "lines") {
      part = e.p;
      const len = e.b.length / e.n;
      // the lines of this batch inside y0 .. y0 + ny, into one buffer
      const from = Math.max(y0, seen),
        to = Math.min(y0 + ny, seen + e.n);
      if (to > from) {
        if (!band) band = new Uint8Array(ny * len);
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
  for (const n of j.frames)
    scanFrame(n).focus = { offset: o.offset, scale: o.scale, source: o.source,
                           sweep: offsetsOf(j).slice(), stats: j.stats || "" };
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
    win = b.window,
    n = b.focus.sweep.length;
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
    const d = await ft(
      "searchDecide",
      win.ppi,
      win.bin,
      j.scan,
      j.width,
      j.reference,
      j.typical,
      j.lean,
    );
    if (d.next != null) {
      j.more = j.more.concat([d.next]);
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify({ sweep: [d.next] }) });
    } else if (d.peak != null) {
      const offset = Math.round(d.peak);
      j.found = { peak: d.peak, top: d.top, width: d.width, crops: d.crops };
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify({ offset }) });
      // this frame's result before the windows after it plan their prior
      // from it (rule 2); the window's own lines refine it (rule 7)
      if (j.frame)
        stripFocusPut(await ft("focusStripPut", j.frame, j.band, j.bucket, d.peak, d.top));
      j.answered = 1;
      const h = j.dof ? Math.round(j.dof / 2) : 0;
      fzAt = [offset, "", h];
      plot();
      st(
        what(j) +
          " · focus " +
          (offset > 0 ? "+" : "") +
          offset +
          " (" +
          d.crops +
          " crop" +
          (d.crops > 1 ? "s" : "") +
          ")" +
          (h ? " · DOF ±" + h + " steps" : ""),
      );
      stats(j, d.stats);
      focusPut(j, { offset, scale: win.ppi * win.bin, source: "search" });
      await calibCheck(win, 0);
      // the windows held behind this search: their prior now
      enqueue(todoFrames());
    } else {
      j.nopeak = 1;
      stats(j, d.stats);
      await api("/api/tasks/" + j.id, { method: "DELETE" });
      st(
        what(j) +
          ": no focus peak (" +
          d.none +
          "): not scanned; Confirm sends them again",
        1,
      );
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
  const c = await ft("focusCalibration", win.ppi, win.bin);
  if (edge)
    fmSay(
      "focus calibration required at " +
        c.bucket +
        ": no peak inside the sweep's reach",
    );
  else if (c.warn)
    fmSay(
      "focus calibration required at " +
        c.bucket +
        ": the map's median offset " +
        c.median +
        " steps is past DOF95 " +
        Math.round(c.dof95),
    );
}
// a task's scores (the engine's search stats): onto its frames'
// focus in the scan once they have one (focusPut takes them then; a
// window with no peak keeps none)
function stats(j, t) {
  j.stats = t || "";
  if (!scan) return;
  for (const n of j.frames) {
    const e = scan.frames.find((f) => f.n === n);
    if (e && e.focus) e.focus.stats = j.stats;
  }
  scanSave();
}
