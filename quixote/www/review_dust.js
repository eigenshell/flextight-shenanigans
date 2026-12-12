// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const PREVIEW_DUST_PPI = 525,
  pvDusting = new Map(),
  pvDustErr = new Map();
async function pvDust(n) {
  while (pvDusting.has(n)) await pvDusting.get(n).catch(() => {});
  const want = dustOf(n) && !pvDustErr.has(n) && !reviewSlim(),
    has = await ft("previewDusted", n).catch(() => -1);
  if (has < 0 || has === (want ? 1 : 0)) return;
  const job = (async () => {
    if (!want) return ft("previewDust", n, null);
    const fr = await ft("previewFrame", n),
      c = await dustCleaner(fr.columns, fr.count, PREVIEW_DUST_PPI);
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
    pvDustErr.set(n, textForUser(e, "it could not run: the JPEG still gets it"));
    st("frame " + n + ": dust removal on the preview: " + pvDustErr.get(n), 1);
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
