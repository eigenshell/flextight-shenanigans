// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function proxyWrite(s) {
  let proxy = { proxy: "the strip proxy" };
  try {
    proxy = await scanRule("proxy", { scan: openScan, id: s });
    const t = await ft("dngText", proxy.words, localClock()),
      b = await ft("stripProxy", t.description, t.date),
      dirs = await scanDirs(s);
    await libWrite(dirs.raw, proxy.file, b);
    if (s !== cur || !openScan) return;
    openScan.proxy = proxy.proxy;
    scanSave();
  } catch (e) {
    st(proxy.proxy + ": " + errText(e), 1);
  }
}
async function replaceTheEndedStreamsProxyWithTheScans(s) {
  if (!openScan.proxy) return proxyWrite(s);
  try {
    await scanDirs(s);
    const scanDir = await (await lib.dir.getDirectoryHandle("scans")).getDirectoryHandle(s),
      f = await libScanFile(s, scanDir, openScan.proxy);
    await ft("proxyLoad", new Uint8Array(await f.arrayBuffer()));
  } catch (e) {
    st(openScan.proxy + ": " + libErr(e) + ": the balance is the new preview's", 1);
  }
}
