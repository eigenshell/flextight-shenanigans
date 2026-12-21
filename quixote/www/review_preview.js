// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const slideOf = () => scanFacts().film === "slide",
  partHeaderOrStandard = async (partHeader) =>
    (await scanRule("header", { head: partHeader || "", px: liveBar.px })).header,
  standardPreviewHeader = () => partHeaderOrStandard("");
async function streamStart(screenOnlyKeepJob) {
  streamedPreview = { begun: 0, pend: [], at: 0, grid: 0, dead: 0, live: 1, keep: screenOnlyKeepJob || "",
                      framesBefore: new Set(frames.map((f) => f.n)), oriented: new Set() };
  if (!screenOnlyKeepJob) orientReady();
  if (!screenOnlyKeepJob) {
    frames = [];
    sel = 0;
  }
  pickNextSealedFrame = 0;
  pvOk = 0;
  drawMarks();
  meta = await standardPreviewHeader();
  const alreadyPulledPreview = pvOpen();
  if (alreadyPulledPreview && alreadyPulledPreview.td) pvFollow(alreadyPulledPreview.td);
  await edits();
  jobs();
  drawBig();
}
async function streamGrow(p, b) {
  if (streamedPreview.dead) return;
  if (b && b.length) streamedPreview.pend.push(b);
  try {
    if (!streamedPreview.begun) {
      const cal = p.cal();
      if (!cal) throw new Error("the scanner sent no calibration: scan again");
      dmaxFromFreshScan(cal, p.head);
      await ft("streamBegin", cal, await partHeaderOrStandard(p.head), p.faul, slideOf(), holderOf());
      streamedPreview.begun = 1;
      pvOk = 1;
    }
    while (streamedPreview.pend.length) {
      const b = streamedPreview.pend.shift();
      await sealed(await ft.t("streamFeed", [b.buffer], b));
    }
  } catch (e) {
    streamedPreview.dead = 1;
    st(plainAfterLog("preview", e, "the preview's frames could not be found: " + textForUser(e, "press Preview again")), 1);
  }
}
async function sealed(r) {
  if (!r || streamedPreview.keep) return;
  if (r.grid) streamedPreview.grid = 1;
  if (!r.frames.length) return;
  if (!jobBeforePreviewAgain) await turnNewPreviewFramesRightSideUp(r.frames.map((f) => f.n));
  for (const f of r.frames) frames.push(f);
  drawMarks();
  jobs();
  if (!sel || pickNextSealedFrame) {
    while (qStale()) await qSync();
    const p = r.frames.find((f) => stateOf(f) === "pending") || r.frames[0];
    await pick(p.n);
  }
}
async function turnNewPreviewFramesRightSideUp(numbers) {
  if (!streamedPreview.framesBefore) return;
  const fresh = numbers.filter((n) => !streamedPreview.framesBefore.has(n) && !streamedPreview.oriented.has(n));
  for (const n of fresh) streamedPreview.oriented.add(n);
  const turned = await orientNewPreviewFrames(fresh);
  for (const t of turned) turns[t.n] = t.rotate;
  if (turned.length) scanSave();
}
async function previewDone(ok, j) {
  const s = cur,
    end = () => {
      j.closed = 1;
      j.state = j.srv;
      streamedPreview.live = 0;
      pvSay();
    };
  if (streamedPreview.td) await streamedPreview.td.done;
  if (s !== cur) return;
  if (!streamedPreview.begun || liveBar.engineRefused || streamedPreview.dead) {
    end();
    if (streamedPreview.keep) {
      pvSay("the scan's preview was not scanned again");
      return ($("again").hidden = false), st("preview: not scanned again", 1);
    }
    if (j.srv === "failed") st(failureSaid(j), 1);
    return load();
  }
  end();
  if (ok)
    await sealed(
      await ft("streamEnd").catch(
        (e) => (st("preview: " + textForUser(e, "its last frames could not be found: press Preview again"), 1), null),
      ),
    );
  if (ok) await holderCheck();
  if (streamedPreview.keep) {
    if (streamedPreview.p) meta = await partHeaderOrStandard(streamedPreview.p.head);
    try {
      await ft("framesSet", streamedPreview.keep);
      frames = (await ft("jobJson", meta)).frames;
      sortFrames();
    } catch (e) {
      st(plainAfterLog("job", e, textForUser(e, "the frames you kept could not be restored")), 1);
    }
    await replaceTheEndedStreamsProxyWithTheScans(s);
    if (s !== cur) return;
    pvImg = copyBar();
    if (streamedPreview.td) SD.drop(streamedPreview.td);
    if (jobWaitsForPreviewEnd) await putJob();
    drawStrip();
    jobs();
    while (qStale()) await qSync();
    const first = frames.find((f) => stateOf(f) === "pending") || frames[0];
    if (sel) await redraw();
    else if (first) await pick(first.n);
    await recoverQueue(s);
    return;
  }
  if (ok && jobBeforePreviewAgain) {
    await redetectNow();
    await turnNewPreviewFramesRightSideUp(frames.map((f) => f.n));
  }
  if (streamedPreview.p) meta = await partHeaderOrStandard(streamedPreview.p.head);
  if (ok && frames.length && openScan) openScan.detected = await ft("jobText");
  await proxyWrite(s);
  if (s !== cur) return;
  await putJob();
  pvImg = copyBar();
  if (streamedPreview.td) SD.drop(streamedPreview.td);
  drawStrip();
  jobs();
  if (!frames.length) {
    $("again").hidden = false;
    st(ok ? "no frame found" : "stopped: no frame found yet");
  }
}
async function redetectNow() {
  const old = jobBeforePreviewAgain;
  jobBeforePreviewAgain = "";
  try {
    const r = await ft("framesRedetect", old, meta);
    frames = (await ft("jobJson", meta)).frames;
    sortFrames();
    undoClear();
    st(await ft("redetectSaid", r));
  } catch (e) {
    st(plainAfterLog("redetect", e, "frames could not be found again: " + textForUser(e, "press Preview again")), 1);
  }
}
function pvFollow(td) {
  const followedPreview = streamedPreview;
  streamedPreview.td = td;
  td.onEachInTurnWithReplay(async (e) => {
    if (streamedPreview !== followedPreview || e.p && e.p.crop) return;
    if (e.ev === "head") {
      streamedPreview.p = e.p;
      meta = await partHeaderOrStandard(e.p.head);
      await frameResolutionsReadForThePreview(e.p.head || "");
    } else if (e.ev === "lines") await liveFeed(e.p, e.b);
  });
}
let pvWait = null;
function pvHeld(s) {
  if (s !== cur) return Promise.reject(new Error("another scan opened"));
  if (pvOk && !streamedPreview.live) return Promise.resolve();
  if (!pvWait) {
    const w = (pvWait = {});
    w.p = new Promise((y, n) => ((w.y = y), (w.n = n)));
  }
  return pvWait.p;
}
function pvSay(neverWillWhy) {
  const w = pvWait;
  if (!w) return;
  if (pvOk && !streamedPreview.live) w.y();
  else if (neverWillWhy) w.n(new Error(neverWillWhy));
  else return;
  pvWait = null;
}
