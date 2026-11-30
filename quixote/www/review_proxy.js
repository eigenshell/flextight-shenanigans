// SPDX-License-Identifier: GPL-2.0-or-later
// The strip's proxy (raw/strip.dng): the one source of its balance.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// the strip's proxy (plan Q5: the one source of its balance, at scan
// time and at every re-apply) as raw/strip.dng, named in the scan: at
// the preview's end, ended or stopped (a stopped one's from its rows)
const PROXY = "strip.dng";
async function proxyWrite(s) {
  try {
    const d = new Date(),
      p = (x) => String(x).padStart(2, "0"),
      b = await ft("stripProxy",
        "holder=" + holderOf() + " scan=" + s + " emulsion=" + emOf() + " proxy=strip",
        d.getFullYear() + ":" + p(d.getMonth() + 1) + ":" + p(d.getDate()) + " " +
          p(d.getHours()) + ":" + p(d.getMinutes()) + ":" + p(d.getSeconds())),
      dirs = await scanDirs(s);
    // written whole (a failure leaves the one before as it was)
    await libWrite(dirs.raw, PROXY, b);
    if (s !== cur || !scan) return;
    scan.proxy = "raw/" + PROXY;
    scanSave();
  } catch (e) {
    st("raw/" + PROXY + ": " + errText(e), 1);
  }
}
// a preview for the screen only (recover): the scan's own balance kept,
// its raw/strip.dng the engine's proxy again (the re-preview's end made
// one from its own rows); a scan without one keeps the new one
async function proxyKeep(s) {
  if (!scan.proxy) return proxyWrite(s);
  try {
    const d = await scanDirs(s),
      i = scan.proxy.lastIndexOf("/"),
      f = await (await d.raw.getFileHandle(scan.proxy.slice(i + 1))).getFile();
    await ft("proxyLoad", new Uint8Array(await f.arrayBuffer()));
  } catch (e) {
    st(scan.proxy + ": " + libErr(e) + ": the balance is the new preview's", 1);
  }
}
