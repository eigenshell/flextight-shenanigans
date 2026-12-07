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
      st("job: " + e.message, 1);
    }
  await putJob();
}
async function putJob() {
  if (!frames.length) return;
  if (pvOpen()) {
    jobWaitsForPreviewEnd = 1;
    return;
  }
  const spec = planSpec(
    frames.filter((f) => dec[f.n] !== "skipped").map((f) => f.n),
    1,
  );
  try {
    const r = await ft("planFrames", spec);
    if (!r) return;
    await planFromJobTextAsReloadWould(r.text);
    if (!openScan) return;
    openScan.job = r.text;
    scanPrune();
    scanSave();
    scanHasPageJob = 1;
    jobWaitsForPreviewEnd = 0;
    if (sel) estSay(sel);
  } catch (e) {
    st("job: " + e.message, 1);
  }
}
async function planFor(plannedFrameNumbers) {
  const r = await ft("planFrames", planSpec(plannedFrameNumbers, 0));
  await planFromJobTextAsReloadWould(r.text);
  return await ft("planDofs", meta);
}
