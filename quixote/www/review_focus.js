// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const replaySharp = (j) => ft("probeReplay", j.sharp);
function afterFollow(j, td, checks) {
  const s = cur;
  let seen = 0,
    part = null,
    band = null,
    got = 0,
    g = null;
  const bandAsked = checks.then(async (c) =>
    c.probe_band ? { band: await ft("probeBand", ...c.probe_band).catch(() => null) } : null,
  );
  const bandScoreOrNull = async (raw) => {
    const px = +(part.kv.px || 0),
      region = (await ft("window", "band", JSON.stringify({ band: g, px, bytes: raw.length }))).region;
    if (!region) return null;
    const r = await ft(
      "regionSharp",
      raw,
      part.cal(),
      await partHeaderOrStandard(part.head),
      part.faul,
      region.x0,
      region.nx,
    );
    return r.sharp;
  };
  const putTheProbesPeakIntoTheMap = async () => {
    const day = await ft("day", localClock());
    await putLineTheEnginesMapAlreadyHas(
      s,
      await ft("focusmapFound", { bucket: j.bucket, scan: j.scan, found: j.found }, day),
      [j.focusChosenLine],
    );
    estRedo();
  };
  const checkOnlyForTheRecord = async (raw) => {
    const score = await bandScoreOrNull(raw).catch(() => null),
      c = await ft("probeCheck", score, j.found).catch(() => ({ check: null }));
    scanLog(s, "focus.finished_check", { frames: j.frames, result: c.check }, [j.focusChosenLine]);
    checkPut(j, c.check);
  };
  td.onEachInTurnWithReplay(async (e) => {
    if (s !== cur || (e.p && e.p.crop)) return;
    const probed = await bandAsked;
    if (!probed) return;
    if (e.ev === "lines") {
      if (!g) g = probed.band;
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
      putTheProbesPeakIntoTheMap().catch((err) => fmSay(what(j) + ": focus map not updated: " + textForUser(err, "its focus could not be added"), err, s));
      checkOnlyForTheRecord(raw);
    }
  });
}
const FILM_SHIFT_LOOKS_AT_MM = 6,
  PREVIEW_LINES_PER_INCH = 525,
  MM_PER_INCH = 25.4;
function filmShiftFollow(j, td) {
  const s = cur;
  let isOver = false,
    seen = 0,
    got = 0,
    every = 1,
    wanted = 0,
    firstLines = null;
  const over = (mayTheNextFrameFollow) => {
    if (isOver) return;
    isOver = true;
    j.isFilmShiftKnown = true;
    if (mayTheNextFrameFollow && s === cur) queueTheNextFrame(s);
  };
  td.done.then(over);
  td.onEachInTurnWithReplay(async (e) => {
    if (isOver || e.ev !== "lines" || e.p.crop) return;
    const p = e.p,
      len = e.b.length / e.n;
    if (!firstLines) {
      const isJoinedAfterTheFirstLines = e.at > 0;
      if (isJoinedAfterTheFirstLines) return over(true);
      const linesPerMm = +p.kv.ppi / MM_PER_INCH;
      every = Math.max(1, Math.floor(+p.kv.ppi / (2 * PREVIEW_LINES_PER_INCH)));
      wanted = Math.min(Math.ceil((FILM_SHIFT_LOOKS_AT_MM * linesPerMm) / every), Math.floor(p.lines / every));
      firstLines = new Uint8Array(wanted * len);
    }
    for (let i = (every - (seen % every)) % every; i < e.n && got < wanted; i += every)
      firstLines.set(e.b.subarray(i * len, (i + 1) * len), got++ * len);
    seen += e.n;
    if (got < wanted) return;
    try {
      if (s === cur) await filmShiftMeasure(s, j, p, every, firstLines);
    } catch (err) {
      logSay("film", what(j) + ": shift not measured: " + errText(err), s);
    }
    firstLines = null;
    over(td.state !== "done" || td.ok);
  });
}
async function filmShiftMeasure(s, j, p, every, firstLines) {
  const r = await ft("filmShift", j.frame, every, firstLines, p.cal(), await partHeaderOrStandard(p.head), p.faul);
  logSay("film", what(j) + ": " + (r.is_measured ? "the film lies " : "no clear match, kept at ") + r.shift_mm +
    " mm past the preview (match " + r.match + ", next best " + r.next_best + ")", s);
  if (s === cur) stripFocusPut(r.focus);
}
async function filmShiftForget() {
  const focusOrNothing = await ft("filmShiftForget");
  if (focusOrNothing) stripFocusPut(focusOrNothing);
}
async function queueTheNextFrame(scanId) {
  try {
    while (qStale()) await qSync();
  } catch (e) {
    return st(textForUser(e, QUEUE_NOT_READ), e, scanId);
  }
  const doesTheCountdownQueueThem = !!cancelCountdown;
  if (cur === scanId && !doesTheCountdownQueueThem) enqueue(todoFrames());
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
const focusProbes = new Map();
function focusProbeOf(scanId, task) {
  const key = scanId + "/" + task;
  if (!focusProbes.has(key)) focusProbes.set(key, { startLine: null, received: new Set(), crops: new Map(), failures: new Set() });
  return focusProbes.get(key);
}
const focusStartSay = neverStoppingTheQueue((scanId, j, queuedLine) => {
  if (!j.body.focus.sweep) return;
  focusProbes.delete(scanId + "/" + j.id);
  focusProbeOf(scanId, j.id).startLine = scanLog(scanId, "focus.start", {
    frames: j.frames, expected: j.scan, source: j.src, sweep: j.body.focus.sweep,
    reference: j.reference, half_depth: Math.round((j.dof || 0) / 2),
  }, [queuedLine]);
});
function focusCropsReceivedSay(scanId, j, td) {
  td.onEachInTurnWithReplay(({ ev, p }) => {
    const { startLine, received } = focusProbeOf(scanId, j.id);
    if (!startLine || ev !== "lines" || !p.crop || p.lineCount < p.lines || received.has(p.crop)) return;
    received.add(p.crop);
    scanLog(scanId, "focus.crop_received", { frames: j.frames, task_crop: p.crop }, [startLine]);
  });
}
function focusCropSay(scanId, j, part, offset, sharpness) {
  const { startLine, crops } = focusProbeOf(scanId, j.id),
    line = scanLog(scanId, "focus.crop", { frames: j.frames, frame: j.frame, task_crop: part, offset, sharpness }, [startLine]);
  crops.set(part, line);
  return line;
}
function focusCropLinesIfAllAreKnown(scanId, j) {
  const { crops } = focusProbeOf(scanId, j.id),
    lines = j.sharp.map((_, i) => crops.get(i + 1));
  return lines.every(Boolean) ? lines : [];
}
function focusFailedSay(scanId, j, stage, e, verdictLine) {
  const { failures } = focusProbeOf(scanId, j.id),
    why = e.cause || errText(e),
    failure = stage + ": " + why;
  if (failures.has(failure)) return;
  failures.add(failure);
  scanLog(scanId, "focus.failed", { frames: j.frames, why },
    verdictLine ? [verdictLine] : focusCropLinesIfAllAreKnown(scanId, j));
}
async function answer(j) {
  if (j.answering || j.closed || j.answered) return;
  j.answering = 1;
  const scanId = cur;
  let step;
  try {
    step = await probeStepOnTheCropsArrived(j);
  } catch (e) {
    j.answering = 0;
    focusFailedSay(scanId, j, "step", e);
    return st(what(j) + ": " + textForUser(e, "the focus could not be measured"), e, scanId);
  }
  if (!step.measure.length) {
    j.answering = 0;
    return;
  }
  const s = cur,
    win = j.body.window,
    cropsToKeep = [];
  let verdictLine = null;
  try {
    await replaySharp(j);
    focusCropSharpness = j.sharp.slice();
    const td = pull(j);
    for (const [k, offset] of step.measure) {
      const p = td && (await td.part(k)),
        cal = p && p.cal();
      if (s !== cur) return;
      if (!cal) {
        const why = "crop " + k + ": " + ((td && (td.browserError || td.why)) || "no data");
        throw new Error(plainAfterLog("focus", j.name + " " + why, "the focus crops did not arrive", scanId), { cause: why });
      }
      const r = await ft("probeAdd", offset, p.raw, cal, await partHeaderOrStandard(p.head), p.faul);
      if (s !== cur) return;
      j.sharp.push([offset, r.sharp]);
      keep(j);
      cropsToKeep.push([focusCropScored(scanId, j, k, offset), p, focusCropSay(scanId, j, k, offset, r.sharp)]);
      focusCropSharpness.push([offset, r.sharp]);
      plot();
    }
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
      !!j.body.single_pass,
    );
    if (d.act === "sweep") {
      j.more = j.more.concat(d.focus_body.sweep);
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify(d.focus_body) });
      scanLog(scanId, "focus.more", { frames: j.frames, sweep: d.focus_body.sweep },
        focusCropLinesIfAllAreKnown(scanId, j));
    } else if (d.act === "focus") {
      const offset = d.offset;
      j.found = d.found;
      keep(j);
      await api(P, { method: "PUT", body: JSON.stringify(d.focus_body) });
      const cropLines = focusCropLinesIfAllAreKnown(scanId, j);
      verdictLine = j.focusChosenLine = d.found
        ? scanLog(scanId, "focus.chosen", {
            frames: j.frames, frame: j.frame, offset, peak: d.peak, top: d.top,
            expected: d.focus.expected, crops: d.crops,
          }, cropLines)
        : scanLog(scanId, "focus.not_found", { frames: j.frames, why: d.none }, cropLines);
      scanLogTaskOf(lastQ.boot, j.id).focusChosenLine = verdictLine;
      if (d.found) await putTheFramesFocusForTheWindowsAfterIt(j, d.peak, d.top);
      j.answered = 1;
      focusTakenWithHalfDof = [offset, "", d.half];
      plot();
      st(d.say, !d.found, scanId);
      focusPut(j, Object.assign({}, d.focus, { crops: j.sharp }));
      await calibCheck(scanId, win, d.calibration, j.focusChosenLine);
      if (!j.body.single_pass) {
        while (qStale()) await qSync();
        enqueue(todoFrames());
      }
    } else {
      j.nopeak = 1;
      verdictLine = scanLog(scanId, "focus.not_found", { frames: j.frames, why: d.none },
        focusCropLinesIfAllAreKnown(scanId, j));
      await api("/api/tasks/" + j.id, { method: "DELETE" });
      st(d.say, 1, scanId);
      if (d.calibration !== null) await calibCheck(scanId, win, d.calibration, verdictLine);
    }
  } catch (e) {
    focusFailedSay(scanId, j, "answer", e, verdictLine);
    j.nopeak = 1;
    st(what(j) + ": focus: " + textForUser(e, "it could not be measured") + ": not scanned", e, scanId);
    await api("/api/tasks/" + j.id, { method: "DELETE" }).catch(() => {});
  } finally {
    j.answering = 0;
    for (const [crop, part, line] of cropsToKeep) focusCropKeep(crop, part, line);
  }
  if (cur === scanId) answerTheCropsThatCameWhileAnswering(j);
}
function answerTheCropsThatCameWhileAnswering(j) {
  if (j.srv === "waiting" && !j.closed && !j.answered && !j.nopeak) answer(j);
}
async function calibCheck(scanId, win, probeFoundNoPeakInReach, cause) {
  const c = await ft("focusCalibration", win.ppi, win.bin),
    m = await ft("calibrationSaid", c, probeFoundNoPeakInReach);
  scanLog(scanId, "focus.calibration", { result: c, said: m }, [cause]);
  if (m) fmSay(m, undefined, scanId);
}
