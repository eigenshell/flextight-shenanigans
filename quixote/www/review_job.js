// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const isStructural = (jobText) => ft("jobIsStructural", jobText);
const planFromJobTextAsReloadWould = (jobText) => ft("planLoad", jobText);
async function ownJob() {
  const j = openScan.job,
    pj = openScan.detected;
  if (j && j !== pj)
    try {
      if (await isStructural(j)) {
        await ft("framesSet", j);
        frames = (await ft("jobJson", meta)).frames;
        sortFrames();
        await putJob();
        await printSync();
        scanHasPageJob = 1;
        return;
      }
      await ft("streamWindows", j);
      await ft("planLoad", j);
      scanHasPageJob = 1;
      return;
    } catch (e) {
      st(plainAfterLog("job", e, textForUser(e, "the scan's frames could not be loaded")), 1);
    }
  await putJob();
}
async function putJob() {
  if (!frames.length) return;
  if (pvOpen()) {
    jobWaitsForPreviewEnd = 1;
    return;
  }
  const s = cur,
    scan = openScan,
    spec = planSpec(
      frames.map((f) => f.n),
      1,
      dec,
    ),
    planned = spec.planned.filter((n) => dec[n] !== "skipped" && pxOf(n)),
    decisionLines = linesOfTheDecisionsInUse(s, planned);
  try {
    const r = await ft("planFrames", spec);
    if (!r) return;
    scanPlannedSay(s, planned, decisionLines, r);
    await planFromJobTextAsReloadWould(r.text);
    if (!openScan || openScan !== scan) return;
    openScan.job = r.text;
    scanPrune();
    scanSave();
    scanHasPageJob = 1;
    jobWaitsForPreviewEnd = 0;
    if (sel) estSay(sel);
  } catch (e) {
    st(plainAfterLog("job", e, textForUser(e, "the frames could not be planned: change a frame to try again")), 1);
  }
}
async function planFor(plannedFrameNumbers) {
  const s = cur,
    decisionLines = linesOfTheDecisionsInUse(s, plannedFrameNumbers),
    confirmed = frames.map((f) => f.n).filter((n) => dec[n] === "confirmed"),
    { dofs, tasks, ...planned } = await ft("planScans", planSpec(plannedFrameNumbers, 0), confirmed, meta, s, singlePassIsOn());
  return { dofs, tasks, plannedLine: scanPlannedSay(s, plannedFrameNumbers, decisionLines, planned), decisionLines };
}
