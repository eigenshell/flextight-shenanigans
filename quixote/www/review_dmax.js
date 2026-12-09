// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let dmaxNotMeasuredWhy = "";
async function dmaxFromFreshScan(cal, head) {
  if (!ctl()) return;
  try {
    const fresh = await ft("dmaxFresh", cal, head || "", liveBar.px, today());
    if (fresh.put === null) throw new Error(fresh.why);
    estRedo();
    await api("/api/dmax.txt", { method: "PUT", body: fresh.put });
    dmaxNotMeasuredWhy = "";
  } catch (e) {
    dmaxNotMeasuredWhy = e.message;
    console.warn("Dmax not measured: " + e.message);
  }
}
