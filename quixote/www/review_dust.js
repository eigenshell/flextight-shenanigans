// SPDX-License-Identifier: GPL-2.0-or-later
// Dust removal on the preview (the GPU), and its word under the boxes.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// the preview of a frame with dust removal is cleaned on the GPU (dust.js,
// the preview's 525 ppi) and printed from there: the engine holds the
// cleaned copy (previewDust) until the frame is cut again (previewDusted
// says), so it is cleaned again only then; a frame without prints as
// scanned. One cleaning per frame at a time; one that fails is said once
// (pvDustErr, until the box is ticked again) and the frame prints as
// scanned
const PV_PPI = 525,
  pvDusting = new Map(),
  pvDustErr = new Map();
async function pvDust(n) {
  while (pvDusting.has(n)) await pvDusting.get(n).catch(() => {});
  const want = dustOf(n) && !pvDustErr.has(n),
    has = await ft("previewDusted", n).catch(() => -1);
  if (has < 0 || has === (want ? 1 : 0)) return;
  const job = (async () => {
    if (!want) return ft("previewDust", n, null);
    const fr = await ft("previewFrame", n),
      c = await dustCleaner(fr.columns, fr.count, PV_PPI);
    try {
      const rows = await c.push(fr.rows);
      c.end();
      await ft.t("previewDust", [rows.buffer], n, rows);
    } finally {
      c.free();
    }
  })();
  pvDusting.set(n, job);
  dustSay(n);
  try {
    await job;
  } catch (e) {
    pvDustErr.set(n, e.message);
    st("frame " + n + ": dust removal on the preview: " + e.message, 1);
  } finally {
    pvDusting.delete(n);
    dustSay(n);
  }
}
// the selected frame's dust removal said under its boxes: being taken
// off the preview, off (on which GPU; the preview's 525 ppi takes about a
// quarter of the dust's density, the JPEG from its DNG three quarters:
// notes/despeckle-lab/webgpu-check), or why not
function dustSay(n) {
  const el = $("fds");
  if (!el || n !== sel) return;
  const why = pvDustErr.get(n);
  el.classList.toggle("err", !!why);
  el.title = "the preview's 525 ppi takes about a quarter of the dust's density off, " +
    "the JPEG (from its DNG, at its own resolution) about three quarters";
  el.textContent = !frame(n) || !dustOf(n) ? ""
    : why ? "dust removal on the preview: " + why
    : pvDusting.has(n) ? "dust removal: taking it off the preview on the GPU\u2026"
    : !pvOk ? "dust removal: on the JPEG (no preview here)"
    : "dust removal: off the preview" + (dustGpu ? " on " + dustGpu : "");
}
