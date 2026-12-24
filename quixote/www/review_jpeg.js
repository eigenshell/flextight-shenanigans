// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

function outMadeAsAsked(out, n) {
  return !!out && !!out.dust === dustOf(n) && sameDetail(out.detail, nrOf(n));
}
function dustSet(n, on) {
  const e = openScan && openScan.frames.find((x) => x.n === n);
  if (!frame(n) || !openScan || !ctl()) {
    frameCtrls(n);
    return;
  }
  if (on) dusts[n] = true;
  else delete dusts[n];
  pvDustErr.delete(n);
  scanSave();
  frameCtrls(n);
  redraw();
  const jpegMadeTheOtherWay = e && e.raw && e.out && !outMadeAsAsked(e.out, n);
  if (jpegMadeTheOtherWay) outRender(openScanId, n);
}
function nrSet(n, on) {
  const e = openScan && openScan.frames.find((x) => x.n === n);
  if (!frame(n) || !openScan || !ctl()) {
    frameCtrls(n);
    return;
  }
  nrs[n] = Object.assign({}, on ? NR_ON : NR_OFF);
  pvNrErr.delete(n);
  scanSave();
  frameCtrls(n);
  redraw();
  const jpegMadeTheOtherWay = e && e.raw && e.out && !outMadeAsAsked(e.out, n);
  if (jpegMadeTheOtherWay) outRender(openScanId, n);
}
function outRender(id, n) {
  const say = (m, bad) => wrSay(n, "frame " + n + ": " + m, bad);
  logSay("render", "frame " + n + ": queued, dust " + (dustOf(n) ? "on" : "off") + ", nr " + (nrOn(n) ? "on" : "off"));
  say("its JPEG will be redone");
  const stillMadeTheOtherWay = () => {
    const e = openScanId === id && openScan && openScan.frames.find((x) => x.n === n);
    return !e || !outMadeAsAsked(e.out, n);
  };
  untilDone(scanSave().then(async () => (await isOpenFromThisLibrary(id)) && vwRender(id, n, say, stillMadeTheOtherWay)), DEVELOPING);
}
