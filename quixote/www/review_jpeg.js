// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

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
  const jpegMadeTheOtherWay = e && e.raw && e.out && e.out.dust !== on;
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
  const jpegMadeTheOtherWay = e && e.raw && e.out && !sameDetail(e.out.detail, nrs[n]);
  if (jpegMadeTheOtherWay) outRender(openScanId, n);
}
function outRender(id, n) {
  const say = (m, bad) => wrSay(n, "frame " + n + ": " + m, bad);
  say("its JPEG made again (dust removal " + (dustOf(n) ? "on" : "off") + ", noise reduction " +
      (nrOn(n) ? "on" : "off") + "): queued");
  scanSave().then(() => vwRender(id, n, say));
}
