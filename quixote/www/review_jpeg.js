// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

function outMadeAsAsked(out, n) {
  return !!out && !!out.dust === dustOf(n) && sameDetail(out.detail, nrOf(n));
}
function dustSet(n, on) {
  const e = openScan && openScan.frames.find((x) => x.n === n),
    isAllowed = !!frame(n) && !!openScan && ctl();
  const setting = actionTaken("frame.dust", { frame: n, from: dustOf(n), to: on });
  if (!isAllowed) {
    setting.notDone();
    frameCtrls(n);
    return;
  }
  setting.done();
  dusts[n] = on;
  pvDustErr.delete(n);
  scanSave();
  frameCtrls(n);
  redraw();
  const jpegMadeTheOtherWay = e && e.raw && e.out && !outMadeAsAsked(e.out, n);
  if (jpegMadeTheOtherWay) outRender(openScanId, n);
}
function nrSet(n, on) {
  const e = openScan && openScan.frames.find((x) => x.n === n),
    isAllowed = !!frame(n) && !!openScan && ctl();
  const setting = actionTaken("frame.noise_reduction", { frame: n, from: nrOn(n), to: on });
  if (!isAllowed) {
    setting.notDone();
    frameCtrls(n);
    return;
  }
  setting.done();
  nrs[n] = Object.assign({}, on ? NR_ON : NR_OFF);
  pvNrErr.delete(n);
  scanSave();
  frameCtrls(n);
  redraw();
  const jpegMadeTheOtherWay = e && e.raw && e.out && !outMadeAsAsked(e.out, n);
  if (jpegMadeTheOtherWay) outRender(openScanId, n, !e.out.dust);
}
function outRender(id, n, isDustOptional = false) {
  const say = (m, bad) => wrSay(n, frameSaid(n) + ": " + m, bad, id);
  logSay("render", frameSaid(n) + ": queued, dust " + (dustOf(n) ? "on" : "off") + ", nr " + (nrOn(n) ? "on" : "off"), id);
  say("its JPEG will be redone");
  const stillMadeTheOtherWay = () => {
    const e = openScanId === id && openScan && openScan.frames.find((x) => x.n === n);
    return !e || !outMadeAsAsked(e.out, n);
  };
  untilDone(scanSave().then(async () => (await isOpenFromThisLibrary(id)) && vwRender(id, n, say, stillMadeTheOtherWay, null, isDustOptional)), DEVELOPING, id);
}
