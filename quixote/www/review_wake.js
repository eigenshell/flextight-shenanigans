// SPDX-License-Identifier: GPL-2.0-or-later
// The screen kept awake while this strip has a task on the box.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// Screen Wake Lock (one-scan-path rule 5): held while this strip has a
// task queued, running or waiting here, as a video site holds it; a
// sleeping device stops the scan. Lost when the tab hides: asked again
// when it shows. No API or refused: said once, the scan goes on (plan
// decisions 14, U18)
let wakeLock = null,
  wakeSaid = 0;
async function wakeHold() {
  const want =
    ctl() &&
    [...tk.values()].some((j) => !j.closed && /queued|running|waiting/.test(j.srv));
  if (!want) {
    if (wakeLock) wakeLock.release().catch(() => {});
    wakeLock = null;
    return;
  }
  if (wakeLock || document.visibilityState !== "visible") return;
  // a placeholder while asked: one request at a time
  wakeLock = { release: async () => {} };
  try {
    if (!("wakeLock" in navigator)) throw new Error("no Screen Wake Lock in this browser");
    const l = await navigator.wakeLock.request("screen");
    l.addEventListener("release", () => wakeLock === l && (wakeLock = null));
    wakeLock = l;
    // the scan ended while it was asked
    wakeHold();
  } catch (e) {
    wakeLock = null;
    if (!wakeSaid) fmSay("keep this device awake: a sleeping device stops the scan (" + (e.message || e) + ")");
    wakeSaid = 1;
  }
}
document.addEventListener("visibilitychange", wakeHold);
