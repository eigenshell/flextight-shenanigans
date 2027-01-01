// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const slideOf = () => scanFacts().film === "slide",
  partHeaderOrStandard = async (partHeader) =>
    (await scanRule("header", { head: partHeader || "", px: liveBar.px })).header,
  standardPreviewHeader = () => partHeaderOrStandard("");
async function streamStart(screenOnlyKeepJob) {
  streamedPreview = { begun: 0, pend: [], at: 0, grid: 0, dead: 0, live: 1, keep: screenOnlyKeepJob || "", id: openScanId,
                      framesBefore: new Set(frames.map((f) => f.n)), oriented: new Set() };
  if (!screenOnlyKeepJob) orientReady();
  if (!screenOnlyKeepJob) {
    frames = [];
    sel = 0;
    panelEmpty();
  }
  pickNextSealedFrame = 0;
  pvOk = 0;
  drawMarks();
  const started = streamedPreview,
    header = await standardPreviewHeader();
  if (streamedPreview !== started) return;
  meta = header;
  const alreadyPulledPreview = pvOpen();
  if (alreadyPulledPreview && alreadyPulledPreview.td) pvFollow(alreadyPulledPreview.td);
  await edits();
  jobs();
  drawBig();
}
async function streamGrow(p, b, grown) {
  const left = () => streamedPreview !== grown;
  if (left() || grown.dead) return;
  if (b && b.length) grown.pend.push(b);
  try {
    if (!grown.begun) {
      const cal = p.cal();
      if (!cal) throw new Error("the scanner sent no calibration: scan again");
      dmaxFromFreshScan(cal, p.head, grown.id);
      const head = await partHeaderOrStandard(p.head),
        firstFrame = await libFirstFrame(grown.id);
      if (left()) return;
      firstFrameOfThePreviewShown = firstFrame;
      await ft("streamBegin", cal, head, p.faul, slideOf(), holderOf(), firstFrame);
      if (left()) return;
      grown.begun = 1;
      pvOk = 1;
    }
    while (!left() && grown.pend.length) {
      const b = grown.pend.shift();
      await sealed(await ft.t("streamFeed", [b.buffer], b), grown);
    }
  } catch (e) {
    grown.dead = 1;
    if (left()) return;
    st(plainAfterLog("preview", e, "the preview's frames could not be found: " + textForUser(e, pressToPreviewAgain())), 1);
  }
}
async function sealed(r, followed) {
  const left = () => streamedPreview !== followed;
  if (!r || left() || followed.keep) return;
  if (r.grid) followed.grid = 1;
  if (!r.frames.length) return;
  framesDetectedSay(r, followed);
  if (!jobBeforePreviewAgain) await turnNewPreviewFramesRightSideUp(r.frames.map((f) => f.n), followed);
  if (left()) return;
  for (const f of r.frames) frames.push(f);
  drawMarks();
  jobs();
  if (!sel || pickNextSealedFrame) {
    while (qStale()) await qSync();
    if (left()) return;
    const p = r.frames.find((f) => stateOf(f) === "pending") || r.frames[0];
    await pick(p.n);
  }
}
const boxLinesOf = (followed) => (followed.boxLines = followed.boxLines || new Map());
function framesDetectedSay({ frames: detected, grid }, followed) {
  const { id, td } = followed,
    cause = td && taskRunningLine(td.options.boot, td.options.id);
  for (const f of detected)
    boxLinesOf(followed).set(f.n, scanLog(id, "frame.detected", { frame: f.n, box: frameBox(f), type: f.type, grid }, [cause]));
}
function rotationsChosenSay(numbers, chosenOrNull, followed) {
  for (const n of numbers) {
    const chosen = chosenOrNull && chosenOrNull.find((f) => f.n === n);
    scanLog(followed.id, "frame.rotation_chosen", chosen ? { frame: n, to: chosen.rotate } : { frame: n, ran: false },
      [boxLinesOf(followed).get(n)]);
  }
}
async function turnNewPreviewFramesRightSideUp(numbers, followed) {
  if (!followed.framesBefore) return;
  const fresh = numbers.filter((n) => !followed.framesBefore.has(n) && !followed.oriented.has(n));
  for (const n of fresh) followed.oriented.add(n);
  const chosenOrNull = await orientNewPreviewFramesOrNull(fresh);
  if (streamedPreview !== followed) return;
  rotationsChosenSay(fresh, chosenOrNull, followed);
  const turned = (chosenOrNull || []).filter((f) => f.rotate);
  for (const t of turned) turns[t.n] = t.rotate;
  if (turned.length) scanSave();
}
async function previewDone(ok, j) {
  const s = cur,
    followed = streamedPreview,
    left = () => s !== cur || streamedPreview !== followed,
    end = () => {
      j.closed = 1;
      j.state = j.srv;
      streamedPreview.live = 0;
      pvSay();
    };
  if (followed.td) await followed.td.doneWithItsReplay();
  if (left()) {
    const isStartedOverForThisTask = s === cur && stripTasksById.get(j.id) === j;
    return isStartedOverForThisTask && previewDone(ok, j);
  }
  const { ok: isWhole, isLostForGood } = followed.td || {};
  if (!streamedPreview.begun || liveBar.engineRefused || streamedPreview.dead) {
    end();
    if (streamedPreview.keep) {
      pvSay("the scan's preview was not scanned again");
      st("preview: not scanned again", 1);
      return false;
    }
    if (j.srv === "failed") st(failureSaid(j), 1);
    await load();
    return !left() && !!isLostForGood;
  }
  end();
  let areAllFramesFound = false;
  if (ok) {
    const last = await ft("streamEnd").catch(
      (e) => (st("preview: " + textForUser(e, "its last frames could not be found: " + pressToPreviewAgain()), e), null),
    );
    areAllFramesFound = !!last && isWhole;
    await sealed(last, followed);
  }
  if (left()) return false;
  if (ok) await holderCheck();
  if (left()) return false;
  if (streamedPreview.keep) {
    if (streamedPreview.p) meta = await partHeaderOrStandard(streamedPreview.p.head);
    try {
      await ft("framesSet", streamedPreview.keep);
      frames = (await ft("jobJson", meta)).frames;
      sortFrames();
    } catch (e) {
      st(plainAfterLog("job", e, textForUser(e, "the frames you kept could not be restored")), 1);
    }
    await balanceTheStripOnTheScansPreview(s);
    if (s !== cur) return false;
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
    return false;
  }
  if (ok && jobBeforePreviewAgain) {
    await redetectNow(followed);
    if (left()) return false;
    await turnNewPreviewFramesRightSideUp(frames.map((f) => f.n), followed);
    if (left()) return false;
  }
  if (followed.p) {
    const header = await partHeaderOrStandard(followed.p.head);
    if (left()) return false;
    meta = header;
  }
  if (ok && frames.length && openScan) {
    const detected = await ft("jobText");
    if (left()) return false;
    openScan.detected = detected;
  }
  await previewWrite(s, true);
  if (left()) return false;
  await putJob();
  if (left()) return false;
  pvImg = copyBar();
  if (streamedPreview.td) SD.drop(streamedPreview.td);
  drawStrip();
  jobs();
  if (!frames.length) st(ok ? "no frame found" : "stopped: no frame found yet");
  return !frames.length && (areAllFramesFound || !!isLostForGood);
}
function framesMatchedSay(result, before, followed) {
  const { id } = followed,
    boxLines = boxLinesOf(followed),
    after = frameBoxes(),
    changed = changedBoxes(before, after),
    again = scanLogLatest(id, "preview.again"),
    matched = scanLog(id, "frames.matched", { result, before, after },
      [...boxLines.values(), lineSurelyChangedSomething(again) ? again : null]);
  for (const n of Object.keys({ ...changed.before, ...changed.after }))
    boxLines.set(+n, scanLog(id, "frame.changed",
      { frame: +n, from: changed.before[n] ?? null, to: changed.after[n] ?? null }, [matched]));
}
async function redetectNow(followed) {
  const old = jobBeforePreviewAgain;
  jobBeforePreviewAgain = "";
  try {
    await ft("frameLabels", frameLabels());
    const r = await ft("framesRedetect", old, meta),
      matched = (await ft("jobJson", meta)).frames,
      before = frameBoxes();
    frames = matched;
    sortFrames();
    if (streamedPreview === followed) framesMatchedSay(r, before, followed);
    undoClear();
    st(await ft("redetectSaid", r));
  } catch (e) {
    st(plainAfterLog("redetect", e, "frames could not be found again: " + textForUser(e, pressToPreviewAgain())), 1);
  }
}
function pvFollow(td) {
  const followedPreview = streamedPreview;
  streamedPreview.td = td;
  td.onEachInTurnWithReplay(async (e) => {
    if (streamedPreview !== followedPreview || e.p && e.p.crop) return;
    if (e.ev === "head") {
      streamedPreview.p = e.p;
      const header = await partHeaderOrStandard(e.p.head);
      if (streamedPreview !== followedPreview) return;
      meta = header;
      await frameResolutionsReadForThePreview(e.p.head || "");
    } else if (e.ev === "lines") await liveFeed(e.p, e.b, followedPreview);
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
