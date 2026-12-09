// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let dmaxNotMeasuredWhy = "";
async function dmaxFromFreshScan(cal, head) {
  if (!ctl()) return;
  try {
    const t = await ft("dmaxMeasure", cal, await partHeaderOrStandard(head), today());
    estRedo();
    await api("/api/dmax.txt", { method: "PUT", body: t });
    dmaxNotMeasuredWhy = "";
  } catch (e) {
    dmaxNotMeasuredWhy = e.message;
    console.warn("Dmax not measured: " + e.message);
  }
}
