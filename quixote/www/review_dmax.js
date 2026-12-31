// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function dmaxFromFreshScan(cal, head, strip) {
  if (!ctl()) return;
  try {
    await scannerSettingsReadAgainForAnotherScanner();
    const fresh = await ft("dmaxFresh", cal, head || "", liveBar.px, today(), strip);
    const hasNothingToMeasure = fresh.put === null && !fresh.why;
    if (hasNothingToMeasure) return;
    if (fresh.put === null) throw new Error(fresh.why);
    estRedo();
    await api("/api/dmax.txt", { method: "PUT", body: fresh.put });
  } catch (e) {
    logSay("dmax", "not measured: " + e.message);
  }
}
