// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let wakeLock = null,
  isWakeFailureLogged = false;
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
    if (!isWakeFailureLogged) logSay("wake", e.message);
    isWakeFailureLogged = true;
  }
}
document.addEventListener("visibilitychange", wakeHold);
