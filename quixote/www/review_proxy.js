// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const STRIP_PROXY_FILE = "strip.dng";
async function proxyWrite(s) {
  try {
    const t = await ft("dngText", { holder: holderOf(), scan: s, emulsion: scanStockId(), proxy: "strip" }, localClock()),
      b = await ft("stripProxy", t.description, t.date),
      dirs = await scanDirs(s);
    await libWrite(dirs.raw, STRIP_PROXY_FILE, b);
    if (s !== cur || !openScan) return;
    openScan.proxy = "raw/" + STRIP_PROXY_FILE;
    scanSave();
  } catch (e) {
    st("raw/" + STRIP_PROXY_FILE + ": " + errText(e), 1);
  }
}
async function replaceTheEndedStreamsProxyWithTheScans(s) {
  if (!openScan.proxy) return proxyWrite(s);
  try {
    const d = await scanDirs(s),
      i = openScan.proxy.lastIndexOf("/"),
      f = await (await d.raw.getFileHandle(openScan.proxy.slice(i + 1))).getFile();
    await ft("proxyLoad", new Uint8Array(await f.arrayBuffer()));
  } catch (e) {
    st(openScan.proxy + ": " + libErr(e) + ": the balance is the new preview's", 1);
  }
}
