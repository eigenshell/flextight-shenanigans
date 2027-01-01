// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const PPI_OF_A_PREVIEW_HEADER_WITHOUT_ONE = 525,
  A_FRAME_BIG_ENOUGH_FOR_DUST_REMOVAL_PX = 4096,
  dustMeasuredByPpi = new Map(),
  pvDusting = new Map(),
  pvDustErr = new Map();
function previewHeaderPpi() {
  const header = (streamedPreview.p && streamedPreview.p.head) || meta || "",
    said = header.match(/^ppi=([\d.]+)$/m);
  return said ? +said[1] : PPI_OF_A_PREVIEW_HEADER_WITHOUT_ONE;
}
function isDustMeasuredAt(ppi) {
  if (!dustMeasuredByPpi.has(ppi))
    dustMeasuredByPpi.set(ppi, ft("dustBegin", A_FRAME_BIG_ENOUGH_FOR_DUST_REMOVAL_PX, A_FRAME_BIG_ENOUGH_FOR_DUST_REMOVAL_PX, ppi, true).then(
      () => true,
      () => false,
    ));
  return dustMeasuredByPpi.get(ppi);
}
async function pvDust(n) {
  while (pvDusting.has(n)) await pvDusting.get(n).catch(() => {});
  const ppi = previewHeaderPpi(),
    want = dustOf(n) && !pvDustErr.has(n) && !reviewSlim() && (await isDustMeasuredAt(ppi)),
    has = await ft("previewDusted", n).catch(() => -1);
  if (has < 0 || has === (want ? 1 : 0)) return;
  const job = (async () => {
    if (!want) return ft("previewDust", n, null);
    const fr = await ft("previewFrame", n),
      c = await dustCleaner(fr.columns, fr.count, ppi);
    try {
      const rows = await c.pushCopyOf(fr.rows);
      await c.end();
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
    const why = textForUser(e, "it could not run"),
      isSaidForAnotherFrame = [...pvDustErr.values()].includes(why);
    pvDustErr.set(n, why);
    if (!isSaidForAnotherFrame) st("frame " + n + ": dust removal on the preview: " + why, e);
  } finally {
    pvDusting.delete(n);
    dustSay(n);
  }
}
function dustSay(n) {
  const el = $("fds");
  if (!el || n !== sel) return;
  const why = pvDustErr.get(n);
  el.classList.toggle("err", !!why);
  el.title = "the preview shows only part of the dust removal; the JPEG gets all of it";
  el.textContent = !frame(n) || !dustOf(n) ? ""
    : why ? "dust removal on the preview: " + why
    : !pvOk && !pvDusting.has(n) ? "dust removal: on the JPEG (no preview here)"
    : "";
}
