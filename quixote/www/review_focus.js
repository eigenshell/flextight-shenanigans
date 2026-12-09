// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const replaySharp = (j) => ft("probeReplay", j.sharp);
function afterFollow(j, td) {
  if (j.kind !== "scan" || j.srv === "done" || j.src !== "probe") return;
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
      await partHeaderOrStandard(part.head),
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
const probeStepAsked = (j) =>
  JSON.stringify({
    sweep: (j.body && j.body.focus.sweep) || null,
    more: j.more || [],
    crops: j.crops || 0,
    measured: j.sharp ? j.sharp.length : 0,
  });
async function probeStepOnTheCropsArrived(j) {
  for (;;) {
    const asked = probeStepAsked(j),
      step = await ft("probeStep", asked);
    if (probeStepAsked(j) === asked) return step;
  }
}
async function answer(j) {
  if (j.answering || j.closed || j.answered) return;
  j.answering = 1;
  let step;
  try {
    step = await probeStepOnTheCropsArrived(j);
  } catch (e) {
    j.answering = 0;
    return st(what(j) + ": " + e.message, 1);
  }
  if (!step.measure.length) {
    j.answering = 0;
    return;
  }
  const s = cur,
    win = j.body.window;
  try {
    await replaySharp(j);
    focusCropSharpness = j.sharp.slice();
    const td = pull(j);
    for (const [k, offset] of step.measure) {
      const p = td && (await td.part(k)),
        cal = p && p.cal();
      if (s !== cur) return;
      if (!cal)
        throw new Error(j.name + " crop " + k + ": " + ((td && td.why) || "no data"));
      const r = await ft("probeAdd", offset, p.raw, cal, await partHeaderOrStandard(p.head), p.faul);
      j.sharp.push([offset, r.sharp]);
      focusCropSharpness.push([offset, r.sharp]);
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
      j.more = j.more.concat(d.focus_body.sweep);
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify(d.focus_body) });
    } else if (d.peak != null) {
      const offset = d.offset;
      j.found = d.found;
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify(d.focus_body) });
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
