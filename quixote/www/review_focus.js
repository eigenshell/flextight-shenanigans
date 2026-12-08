// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const offsetsOf = (j) =>
  j.body && j.body.focus.sweep ? j.body.focus.sweep.concat(j.more || []) : [];
const replaySharp = (j) => ft("probeReplay", j.sharp);
function afterFollow(j, td) {
  if (j.kind !== "share" || j.srv === "done" || j.src !== "probe") return;
  if (!j.body || !j.body.focus.crop) return;
  const s = cur,
    win = j.body.window,
    crop = j.body.focus.crop;
  let seen = 0,
    part = null,
    band = null,
    got = 0,
    g = null;
  const bandAsked = ft("probeBand", win.ppi, win.bin, win.x, win.y, crop.x, crop.y, crop.w, crop.h).catch(() => null);
  const bandScoreOrNull = async (raw) => {
    const px = +(part.kv.px || 0),
      lines = px ? raw.length / (px * 6) : 0;
    const bandReachesPastWindow = !g || lines < 16 || g.x0 >= px;
    if (bandReachesPastWindow) return null;
    const r = await ft(
      "regionSharp",
      raw,
      part.cal(),
      partHeaderOrStandard(part.head),
      part.faul,
      g.x0,
      Math.min(g.nx, px - g.x0),
    );
    return r.sharp;
  };
  const putTheProbesPeakIntoTheMap = async () => {
    const f = j.found,
      day = await ft("day", localClock());
    await putLineTheEnginesMapAlreadyHas(
      await ft("focusmapPeak", j.bucket, f.peak, f.crops, Math.abs(f.peak - j.scan), f.width || 0, f.top || 0, day),
    );
    estRedo();
  };
  const checkOnlyForTheRecord = async (raw) => {
    const score = await bandScoreOrNull(raw).catch(() => null),
      c = await ft("probeCheck", score, j.found).catch(() => ({ check: null }));
    checkPut(j, c.check);
  };
  td.onEachInTurnWithReplay(async (e) => {
    if (s !== cur || (e.p && e.p.crop)) return;
    if (e.ev === "lines") {
      if (!g) g = await bandAsked;
      part = e.p;
      const len = e.b.length / e.n;
      const from = g ? Math.max(g.y0, seen) : 0,
        to = g ? Math.min(g.y0 + g.ny, seen + e.n) : 0;
      if (to > from) {
        if (!band) band = new Uint8Array(g.ny * len);
        band.set(e.b.subarray((from - seen) * len, (to - seen) * len), got);
        got += (to - from) * len;
      }
      seen += e.n;
    } else if (e.ev === "end" && part && j.found) {
      const raw = band ? band.subarray(0, got) : new Uint8Array(0);
      band = null;
      putTheProbesPeakIntoTheMap().catch((err) => fmSay(what(j) + ": focus map not updated: " + err.message));
      checkOnlyForTheRecord(raw);
    }
  });
}
function stripFocusPut(text) {
  if (!openScan) return;
  openScan.focus = text;
  scanSave();
}
async function putTheFramesFocusForTheWindowsAfterIt(j, peak, top) {
  if (j.frame) stripFocusPut(await ft("focusStripPut", j.frame, j.band, j.bucket, peak, top));
}
function focusPut(j, o) {
  if (!openScan) return;
  scanChange(Object.assign({}, o, { op: "focus", frames: j.frames }));
  scanSave();
}
function checkPut(j, check) {
  if (!openScan) return;
  scanChange({ op: "check", frames: j.frames, check });
  scanSave();
}
async function answer(j) {
  if (j.answering || j.closed || j.answered) return;
  const b = j.body;
  if (!b || !b.focus.sweep)
    return st(
      what(j) +
        ": its focus probe waits for an answer this page cannot give (the probe was sent from another page)",
      1,
    );
  if ((j.crops || 0) <= j.sharp.length) return;
  j.answering = 1;
  const s = cur,
    offs = offsetsOf(j),
    win = b.window;
  try {
    await replaySharp(j);
    focusCropSharpness = j.sharp.slice();
    const td = pull(j);
    for (let k = j.sharp.length + 1; k <= j.crops; k++) {
      const p = td && (await td.part(k)),
        cal = p && p.cal();
      if (s !== cur) return;
      if (!cal)
        throw new Error(j.name + " crop " + k + ": " + ((td && td.why) || "no data"));
      const r = await ft("probeAdd", offs[k - 1], p.raw, cal, partHeaderOrStandard(p.head), p.faul);
      j.sharp.push([offs[k - 1], r.sharp]);
      focusCropSharpness.push([offs[k - 1], r.sharp]);
      plot();
    }
    keep(j);
    const P = "/api/tasks/" + j.id + "/focus";
    const d = await ft(
      "probeAnswer",
      win.ppi,
      win.bin,
      j.scan,
      j.width,
      j.reference,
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
      j.found = { peak: d.peak, top: d.top, width: d.width, crops: d.crops, k: d.k };
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify({ offset }) });
      await putTheFramesFocusForTheWindowsAfterIt(j, d.peak, d.top);
      j.answered = 1;
      focusTakenWithHalfDof = [offset, "", d.half];
      plot();
      st(d.say);
      focusPut(j, Object.assign({}, d.focus, { crops: j.sharp }));
      await calibCheck(win, 0);
      while (qStale()) await qSync();
      enqueue(todoFrames());
    } else {
      j.nopeak = 1;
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
  answerTheCropsThatCameWhileAnswering(j);
}
function answerTheCropsThatCameWhileAnswering(j) {
  if (j.srv === "waiting" && !j.closed && !j.answered && !j.nopeak) answer(j);
}
async function calibCheck(win, probeFoundNoPeakInReach) {
  const c = await ft("focusCalibration", win.ppi, win.bin),
    m = await ft("calibrationSaid", c, probeFoundNoPeakInReach);
  if (m) fmSay(m);
}
