// SPDX-License-Identifier: GPL-2.0-or-later
// Dmax measured from a fresh scan's calibration lines.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// Dmax from a fresh scan's calibration lines (ftw_dmax_measure), kept on
// the box (dmax.txt) for the landing page. Never from a replayed scan: an
// old lamp would be dated today. Why a burst could not be measured goes
// to the landing page's Dmax (dmaxWhy), not over the scan's status.
let dmaxWhy = "";
async function dmaxFrom(cal, head) {
  if (!ctl()) return;
  try {
    const t = await ft("dmaxMeasure", cal, metaOf(head), today());
    await api("/api/dmax.txt", { method: "PUT", body: t });
    dmaxWhy = "";
  } catch (e) {
    dmaxWhy = e.message;
    console.warn("Dmax not measured: " + e.message);
  }
}
