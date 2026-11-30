// SPDX-License-Identifier: GPL-2.0-or-later
// A frame's JPEG settings (dust removal, noise reduction) and its JPEG
// made again when they change after it was written.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// a frame's dust removal turned on or off: kept (the scan's
// frames[].dust); a frame already written whose JPEG was made the other
// way gets it again (outRender)
function dustSet(n, on) {
  const e = scan && scan.frames.find((x) => x.n === n);
  if (!frame(n) || !scan || !ctl()) {
    frameCtrls(n);
    return;
  }
  if (on) dusts[n] = true;
  else delete dusts[n];
  pvDustErr.delete(n);
  scanSave();
  frameCtrls(n);
  redraw();
  if (e && e.raw && e.out && e.out.dust !== on) outRender(scanAt, n);
}
// a frame's noise reduction turned on or off: kept (the scan's
// frames[].detail); a frame already written whose JPEG was made the
// other way gets it again (outRender)
function nrSet(n, on) {
  const e = scan && scan.frames.find((x) => x.n === n);
  if (!frame(n) || !scan || !ctl()) {
    frameCtrls(n);
    return;
  }
  nrs[n] = Object.assign({}, on ? NR_ON : NR_OFF);
  scanSave();
  frameCtrls(n);
  if (e && e.raw && e.out && !sameDetail(e.out.detail, nrs[n])) outRender(scanAt, n);
}
// frame n's JPEG made again from its DNG with the scan's recipe, its
// dust removal and noise reduction (viewer.js vwRender: one render at a
// time; dust.js on the GPU), once scan.json holds every change made
// before; each step said under the frames (#qsw)
function outRender(id, n) {
  const say = (m, bad) => wrSay(n, "frame " + n + ": " + m, bad);
  say("its JPEG made again (dust removal " + (dustOf(n) ? "on" : "off") + ", noise reduction " +
      (nrOn(n) ? "on" : "off") + "): queued");
  scanSave().then(() => vwRender(id, n, say));
}
