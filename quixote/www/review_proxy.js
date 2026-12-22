// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function previewWrite(s) {
  let answer = { proxy: "" };
  try {
    answer = await scanRule("proxy", { scan: openScan, id: s });
    const t = await ft("dngText", answer.words, localClock()),
      dng = await ft("previewDng", t.description, t.date),
      dirs = await scanDirs(s);
    await libWrite(dirs.raw, answer.file, dng);
    if (s !== cur || !openScan) return;
    openScan.proxy = answer.proxy;
    scanSave();
  } catch (e) {
    st(plainAfterLog("preview", (answer.proxy || "preview") + ": " + errText(e), "the strip's preview could not be saved"), 1);
  }
}
async function balanceTheStripOnTheScansPreview(s) {
  if (!openScan.proxy) return previewWrite(s);
  try {
    await scanDirs(s);
    const scanDir = await (await lib.dir.getDirectoryHandle("scans")).getDirectoryHandle(s),
      f = await libScanFile(s, scanDir, openScan.proxy);
    await ft("previewLoad", new Uint8Array(await f.arrayBuffer()));
  } catch (e) {
    st(plainAfterLog("preview", openScan.proxy + ": " + libErr(e), "the strip's colour balance could not be read: using the new preview's"), 1);
  }
}
