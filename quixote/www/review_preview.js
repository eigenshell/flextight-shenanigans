// SPDX-License-Identifier: GPL-2.0-or-later
// The streamed preview: its lines into the engine's detector, the frames
// it seals, its end; whether the engine holds it (pvHeld).
// A part of the review screen: review.js lists the parts.
"use strict";

// the standard preview's .txt (a header without the engine's keys)
const PVM = () => "px=" + (lv.px || 666) + "\nx=2\nbin=12\n",
  slideOf = () => filmOf(emOf()) === "slide",
  // a part's .txt (its HEADER, the old .raw.txt's keys): as it is when it
  // has px, x and bin, else after the standard preview's
  metaOf = (t) =>
    t && /^px=/m.test(t) && /^x=/m.test(t) && /^bin=/m.test(t)
      ? t
      : PVM() + (t || "");
const gridNote = () =>
  ($("gridn").textContent = sv.grid
    ? "frames from the holder grid (no gap seen between some frames): check their boxes"
    : "");
// the streamed preview: a new scan's frames from nothing; keep (the
// scan's job): for the screen only, the frames stay (recover)
async function streamStart(keep) {
  sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0, live: 1, keep: keep || "" };
  if (!keep) {
    frames = [];
    sel = 0;
  }
  waiting = 0;
  pvOk = 0;
  drawMarks();
  meta = PVM();
  // a preview already pulled (its snapshot came first): followed anew,
  // its data so far replayed into this stream
  const j = pvOpen();
  if (j && j.td) pvFollow(j.td);
  await edits();
  jobs();
  gridNote();
  drawBig();
}
// raw lines (whole) to the stream: begun at the first (the part's
// calibration and faulty pixels came before its image)
async function streamGrow(p, b) {
  if (sv.dead) return;
  if (b && b.length) sv.pend.push(b);
  try {
    if (!sv.begun) {
      const cal = p.cal();
      if (!cal) throw new Error("no calibration before the image");
      dmaxFrom(cal, p.head);
      await ft("streamBegin", cal, metaOf(p.head), p.faul, slideOf());
      sv.begun = 1;
      pvOk = 1;
    }
    while (sv.pend.length) {
      const b = sv.pend.shift();
      // its last use: moved to the worker (transferred), not copied
      await sealed(await ft.t("streamFeed", [b.buffer], b));
    }
  } catch (e) {
    sv.dead = 1;
    st("preview frames: " + e.message, 1);
  }
}
// frames the detector sealed: to the list, judged at once, locked
async function sealed(r) {
  // a preview for the screen only (recover): the detector's frames are
  // not this strip's (the user's stay)
  if (!r || sv.keep) return;
  if (r.grid && !sv.grid) {
    sv.grid = 1;
    gridNote();
  }
  if (!r.frames.length) return;
  for (const f of r.frames) frames.push(f);
  drawMarks();
  jobs();
  if (!sel || waiting) {
    const p = r.frames.find((f) => stateOf(f) === "pending") || r.frames[0];
    await pick(p.n);
  }
}
// the preview ended (ok) or stopped: the rest of its lines, the open run
// sealed (ok) or dropped (stopped); the scan's proxy, its detected frames
// (the frames the stream found, ok only) and its job if a frame was
// sealed
async function previewDone(ok, j) {
  const s = cur,
    end = () => {
      j.closed = 1;
      j.state = j.srv;
      sv.live = 0;
      pvSay();
    };
  // the box may end before all its data came: the stream to its end
  // (stream.js: its records fed here first)
  if (sv.td) await sv.td.done;
  if (s !== cur) return;
  if (!sv.begun || lv.bad || sv.dead) {
    end();
    // a screen-only preview that failed: not again by itself
    if (sv.keep) {
      pvSay("the scan's preview was not scanned again");
      return ($("again").hidden = false), st("preview: not scanned again", 1);
    }
    return load();
  }
  end();
  if (ok)
    await sealed(
      await ft("streamEnd").catch(
        (e) => (st("preview: " + e.message, 1), null),
      ),
    );
  if (ok) await holderCheck();
  if (sv.keep) {
    // the scan's own frames again, cut from the new rows
    if (sv.p) meta = metaOf(sv.p.head);
    try {
      await ft("framesSet", sv.keep);
      frames = (await ft("jobJson", meta)).frames;
      sortFrames();
    } catch (e) {
      st("job: " + e.message, 1);
    }
    // after streamEnd: its proxy replaced by the scan's (streamBegin
    // dropped any loaded before)
    await proxyKeep(s);
    if (s !== cur) return;
    pvImg = copyBar();
    if (sv.td) SD.drop(sv.td);
    if (jobDirty) await putJob();
    drawStrip();
    jobs();
    const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
    if (sel) await redraw();
    else if (first) await pick(first.n);
    await recoverQueue(s);
    return;
  }
  if (ok && redetect) await redetectNow();
  if (sv.p) meta = metaOf(sv.p.head);
  if (ok && frames.length && scan) scan.detected = await ft("jobText");
  await proxyWrite(s);
  if (s !== cur) return;
  await putJob();
  pvImg = copyBar();
  // the preview's copy here let go (its file stays: a reload reads it)
  if (sv.td) SD.drop(sv.td);
  drawStrip();
  jobs();
  if (!frames.length) {
    $("again").hidden = false;
    st(ok ? "no frame found" : "stopped: no frame sealed");
  }
}
// the new detection in, the user's frames kept (their numbers, shifted with
// the film), the rest numbered from next_frame; the undo stack goes (its
// snapshots point at the old preview)
async function redetectNow() {
  const old = redetect;
  redetect = "";
  try {
    const r = await ft("framesRedetect", old, meta);
    frames = (await ft("jobJson", meta)).frames;
    sortFrames();
    undoClear();
    st(
      r.shift
        ? "user frames kept (film shifted " +
          r.shift[0].toFixed(1) +
          ", " +
          r.shift[1].toFixed(1) +
          " mm)"
        : r.n.length
          ? "user frames kept in place: no detected frame matched"
          : "",
    );
  } catch (e) {
    st("re-detect: " + e.message, 1);
  }
}
// this strip's preview task followed: its data (stream.js; replayed from
// this browser's file first after a reload) into the live bar and the
// stream, in order; a new preview (sv) leaves it
function pvFollow(td) {
  const g = sv;
  sv.td = td;
  td.on(async (e) => {
    if (sv !== g || e.p && e.p.crop) return;
    if (e.ev === "head") {
      sv.p = e.p;
      meta = metaOf(e.p.head);
    } else if (e.ev === "lines") await liveFeed(e.p, e.b);
  });
}
// whether the engine holds scan s's preview (streamed and ended, or
// replayed by load): pvHeld(s) -> a promise kept once it does (at once
// when it does now), broken once it never will. The preview's own steps
// say which (pvSay): its end (previewDone), load once it replayed it or
// found none, review once another scan opens. A new preview
// (streamStart) is waited for in the same way
let pvWait = null;
function pvHeld(s) {
  if (s !== cur) return Promise.reject(new Error("another scan opened"));
  if (pvOk && !sv.live) return Promise.resolve();
  if (!pvWait) {
    const w = (pvWait = {});
    w.p = new Promise((y, n) => ((w.y = y), (w.n = n)));
  }
  return pvWait.p;
}
// a step of the preview through: its waits kept if the engine holds the
// preview now, else broken with why (when given: it never will)
function pvSay(why) {
  const w = pvWait;
  if (!w) return;
  if (pvOk && !sv.live) w.y();
  else if (why) w.n(new Error(why));
  else return;
  pvWait = null;
}
