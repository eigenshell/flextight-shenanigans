// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let wakeLock = null,
  wakeSaid = 0;
const askingPlaceholder = () => ({ release: async () => {} });
async function wakeHold() {
  const want =
    ctl() &&
    [...stripTasksById.values()].some((j) => !j.closed && /queued|running|waiting/.test(j.srv));
  if (!want) {
    if (wakeLock) wakeLock.release().catch(() => {});
    wakeLock = null;
    return;
  }
  if (wakeLock || document.visibilityState !== "visible") return;
  wakeLock = askingPlaceholder();
  try {
    if (!("wakeLock" in navigator)) throw new Error("no Screen Wake Lock in this browser");
    const l = await navigator.wakeLock.request("screen");
    l.addEventListener("release", () => wakeLock === l && (wakeLock = null));
    wakeLock = l;
    wakeHold();
  } catch (e) {
    wakeLock = null;
    if (!wakeSaid) fmSay("keep this device awake: a sleeping device stops the scan (" + (e.message || e) + ")");
    wakeSaid = 1;
  }
}
document.addEventListener("visibilitychange", wakeHold);
