// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function previewWrite(s, isPreviewAgain) {
  let answer = { proxy: "" };
  try {
    const dirs = await scanDirs(s),
      names = isPreviewAgain && openScan.proxy ? [...(await libList(dirs.raw)).keys()] : undefined;
    answer = await scanRule("proxy", { scan: openScan, id: s, preview_file: (await libPlace(s)).preview_file, names });
    const t = await ft("dngText", answer.words, localClock()),
      dng = await ft("previewDng", t.description, t.date);
    await libWrite(dirs.raw, answer.file, dng);
    scanLog(s, "preview.saved", { file: answer.proxy });
    if (s !== cur || !openScan) return;
    openScan.proxy = answer.proxy;
    scanSave();
  } catch (e) {
    scanLog(s, "preview.not_saved", { why: errText(e) });
    st(plainAfterLog("preview", (answer.proxy || "preview") + ": " + errText(e), "the strip's preview could not be saved"), 1);
  }
}
async function balanceTheStripOnTheScansPreview(s) {
  if (!openScan.proxy) return previewWrite(s);
  try {
    await scanDirs(s);
    const f = await libScanFile(s, await vwScanDir(s), openScan.proxy);
    await ft("previewLoad", new Uint8Array(await f.arrayBuffer()));
  } catch (e) {
    st(plainAfterLog("preview", openScan.proxy + ": " + libErr(e), "the strip's colour balance could not be read: using the new preview's"), 1);
  }
}
