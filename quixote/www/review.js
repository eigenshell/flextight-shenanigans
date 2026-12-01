// SPDX-License-Identifier: GPL-2.0-or-later
// The review screen (index.html loads it deferred): the live preview bar
// and the strip's frames as the preview arrives (the engine's streaming
// detector seals each frame once the gap after it shows: it can be judged
// at once and is locked from then on), one at a time (a positive of each,
// its name, crop, turn and C/M/Y/D, confirm or skip), the job list
// (confirmed frames go to the box's batch a moment after the last
// decision; a crop on a frame already scanned asks for a rescan), each
// frame's files written into the library while its window scans, and the
// keymaps (qwerty, dvorak). The scan's own record is the library's
// scans/<id>/scan.json (library.js), held here in memory while the scan
// is open and written whole after each change: Sancho keeps none of it.
// Numbers and pixels come from the engine (ftweb.js); this is glue.
//
// This file opens a scan's review (review) and wires the screen (wire).
// Each other part has its own file, one job each, all sharing
// index.html's globals and each other's (index.html loads them in this
// order, before this file):
//   review_screen.js     markup, styles, the work area's fit
//   review_state.js      the open scan's frames, decisions, settings
//   review_scan.js       scan.json: read, kept in step, written whole
//   review_print.js      the engine's print: film, paper, clicks, turns
//   review_preview.js    the streamed preview and its end
//   review_holder.js     the holder the barcode names
//   review_proxy.js      the strip's proxy (its balance)
//   review_dmax.js       Dmax from a fresh scan's calibration
//   review_reopen.js     a scan opened again from this browser's copy
//   review_recover.js    going on where a scan was left
//   review_job.js        the scan's job: windows planned
//   review_strip.js      the strip bar
//   review_invert.js     Invert: the strip printed
//   review_marks.js      the frames' boxes over the bar
//   review_big.js        the large view and its crop
//   review_prints.js     the large view's print cache and prefetch
//   review_dust.js       dust removal on the preview
//   review_jpeg.js       a frame's JPEG settings, its JPEG made again
//   review_panel.js      the frame panel
//   review_decide.js     confirm, skip, pending
//   review_edit.js       crop, split, merge, draw
//   review_undo.js       the edits' undo and redo
//   review_jobs.js       the job list
//   review_queue.js      the scanner's queue followed
//   review_start.js      confirmed frames sent to the queue
//   review_task.js       a task the box works on
//   review_datastream.js a data stream retrying, said
//   review_session.js    take over, let go, watch
//   review_wake.js       the screen kept awake
//   review_focusmap.js   the focus map and the edge check
//   review_focus.js      the focus search
//   review_focusplot.js  the focus plot
//   review_library.js    the scan's folders and files in the library
//   review_writer.js     each frame's files written as it scans
//   review_keys.js       the keymaps
"use strict";

async function review(s) {
  if (!$("live")) {
    const st_ = document.createElement("style");
    st_.textContent = REVIEW_CSS;
    document.head.append(st_);
    $("rv").innerHTML = HTML;
    wire();
  }
  fitWork();
  // the scan's read first in line: a writer pulled from here on waits
  // for it (scanDirs)
  let opened;
  reviewed = "";
  scanOpened = new Promise((y) => (opened = y));
  // the last scan's pending save first (it holds its scan)
  await scanFlush();
  scan = null;
  scanAt = "";
  film = null;
  ledDone.clear();
  ledFailed.clear();
  frames = [];
  // the undo stack is this page's memory only (plan Q3): a scan opened
  // again starts without one
  undo = { up: [], re: [] };
  dec = {};
  fppi = {};
  fpeek = {};
  dusts = {};
  nrs = {};
  landed = [];
  sel = 0;
  kk = {};
  turns = {};
  nm = {};
  gen = { k: {}, t: {} };
  scanning.clear();
  tk.clear();
  failed.clear();
  task = null;
  rescan.clear();
  wins.clear();
  pvOk = 0;
  // a writer waiting for the last scan's preview: it never comes now
  pvSay("another scan opened");
  pvImg = null;
  bigPrint = null;
  bcClear();
  preDrop();
  invReset();
  for (const q of wrOn.values()) wrFail(q, "another scan opened");
  wrSaid.clear();
  wrFin.clear();
  if ($("qsw")) $("qsw").textContent = "";
  sv = { begun: 0, pend: [], at: 0, grid: 0, dead: 0 };
  waiting = 0;
  jobPut = 0;
  jobDirty = 0;
  gridNote();
  drawMarks();
  $("jobs").innerHTML = "";
  $("fmw").textContent = "";
  edgeMarks.length = 0;
  $("log").textContent = "";
  $("pb").style.width = "0";
  $("again").hidden = true;
  drawBig();
  const touched = qTouch,
    snap = await api("/api/tasks").catch(() => ({ tasks: [] }));
  if (!staleQ(snap)) lastQ = snap;
  if (!ctl()) {
    opened(false);
    return viewer(snap);
  }
  const ok = await scanOpen(s);
  opened(ok);
  if (!ok || s !== cur) return;
  holderSay();
  resPx = new Map();
  try {
    const ps = [...new Set([...PPI, scan.ppi].filter((x) => x > 0))];
    for (const r of await ft("resolutions", ps)) resPx.set(r.ppi, r.px);
  } catch (e) {
    st(e.message, 1);
  }
  await mapBoot().catch((e) => fmSay("focus map: " + e.message));
  // the strip's measured frames (spec 2026-11-25 rules 2, 3): each
  // window's prior and reference are planned from them (scan.focus)
  await ft("focusStripLoad", scan.focus || "");
  if (fm.warn) fmSay(fm.warn);
  // this scan's preview in the queue and not yet taken in by a page (no
  // detected frames in the scan): streamed, the raw read from its start
  // as the live bar reads it; else the scan from its spool and its
  // record. The queue's tasks then follow from the snapshot
  const p = snap.tasks.find((x) => x.strip === s && x.kind === "preview");
  if (p && !scan.detected) {
    liveReset();
    await streamStart();
  } else await load();
  // the queue's tasks from here on; the newest snapshot (one the stream
  // brought meanwhile is newer than review's)
  reviewed = s;
  if (s === cur) await onQueue(staleQ(snap) ? lastQ : snap);
  // not awaited: it may wait for the folder's permission (a click)
  if (s === cur) recoverQueue(s, touched);
}
function wire() {
  $("live").onpointerdown = liveDown;
  $("live").onpointermove = liveMove;
  $("live").onpointerup = liveUp;
  $("live").onpointercancel = () => {
    lvDrag = null;
    drawMarks();
  };
  const b = $("big");
  b.onpointerdown = onDown;
  b.onpointermove = onMove;
  b.onpointerup = onUp;
  b.addEventListener("pointermove", (e) => {
    if (drag || !G) return;
    const [px, py] = cpos(e),
      at = toStrip({ x: px, y: py, w: 0, h: 0 });
    cutAt = at.x;
    drawMarks();
  });
  b.onpointercancel = () => {
    drag = null;
    drawBig();
  };
  $("name").onchange = setName;
  $("fppi").onchange = () => frameSet(sel, +$("fppi").value, peekOf(sel));
  $("fpk").onchange = () => frameSet(sel, ppiOf(sel), $("fpk").checked ? 1 : 0);
  $("fdust").onchange = () => dustSet(sel, $("fdust").checked);
  $("fnr").onchange = () => nrSet(sel, $("fnr").checked);
  $("pfilm").onchange = () => setFilm("printEmulsion", $("pfilm").value);
  $("ppaper").onchange = () => setFilm("printPaper", $("ppaper").value);
  $("tl").onclick = () => turn(-90);
  $("tr").onclick = () => turn(90);
  $("zm").onclick = toggleZoom;
  $("prev").onclick = () => step(-1);
  $("next").onclick = () => step(1);
  $("ok").onclick = () => decide("confirmed");
  $("skip").onclick = () => decide("skipped");
  $("sp").onclick = splitFrame;
  $("mg").onclick = mergeNext;
  $("un").onclick = () => undoEdit(-1);
  $("rd").onclick = () => undoEdit(1);
  $("tc").onclick = cancelStart;
  $("clr").onclick = clearQ;
  $("inv").onclick = invToggle;
  $("kh").onclick = (e) => {
    e.preventDefault();
    keymap();
  };
  $("stop").onclick = async () => {
    qTouch++;
    try {
      await api("/api/tasks/" + task.id, { method: "DELETE" });
      cancelStart();
      st("stopping …");
    } catch (e) {
      st(e.message, 1);
    }
  };
  $("again").onclick = async () => {
    try {
      const old = (scan && scan.job) || "";
      redetect = (await isStructural(old)) ? old : "";
      await redo(cur, "strip");
      await post("/api/tasks", {
        strip: cur,
        kind: "preview",
        name: "strip",
        then: "wait",
      });
      $("pb").style.width = "0";
      liveReset();
      await streamStart();
    } catch (e) {
      st(e.message, 1);
    }
  };
  addEventListener("keydown", onKey);
  // the screen or the header above the work area changed: the work area
  // fitted again, the large view drawn again for its bed (one render for
  // a burst: redraw)
  let bed = "";
  const refit = () => {
    fitWork();
    drawMarks();
    // the review hidden (another screen): nothing to fit; a phone's bed
    // is as tall as its print: only its width counts
    const b = $("bw"),
      now = wideView() ? b.clientWidth + "x" + b.clientHeight : String(b.clientWidth);
    if (!b.clientWidth || (wideView() && !b.clientHeight) || now === bed) return;
    bed = now;
    if (sel && !zoomed) redraw();
  };
  addEventListener("resize", refit);
  new ResizeObserver(refit).observe(document.querySelector("header"));
  new ResizeObserver(refit).observe($("bw"));
}
