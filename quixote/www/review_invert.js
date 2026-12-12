// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let inv = { flipped: 0, refused: 0, img: null, key: "", busy: 0, shown: 0, at: 0, trailing: null };
const INV_PRINT_LONG_SIDE_PX = 1600,
  INV_REPRINT_EVERY_MS = 2000;
function invReset() {
  inv = { flipped: 0, refused: 0, img: null, key: "", busy: 0, shown: 0, at: 0, trailing: null };
}
const negativesPrintedSlidesAsScanned = () => (slideOf() ? 0 : 1),
  invOn = () => (inv.refused ? 0 : negativesPrintedSlidesAsScanned() ^ inv.flipped),
  invAvailable = () => !!(pvOk && (pvImg || (liveBar.scannedRows && liveBar.line))),
  invShown = () => !!(invOn() && inv.shown);
function invToggle() {
  inv.flipped ^= 1;
  inv.refused = 0;
  inv.at = 0;
  drawStrip();
}
async function invRender() {
  const s = cur,
    previewStreaming = !!pvOpen(),
    b = pvImg || liveBar.scannedRows,
    k = [s, scanStockId(), filmPaperKey, previewStreaming ? liveBar.line : "end"].join("|");
  if (!b || inv.busy || k === inv.key) return;
  if (previewStreaming && inv.img && Date.now() - inv.at < INV_REPRINT_EVERY_MS) {
    if (!inv.trailing)
      inv.trailing = clockAfter(INV_REPRINT_EVERY_MS, () => {
        inv.trailing = null;
        if (s === cur) drawStrip();
      });
    return;
  }
  inv.busy = 1;
  inv.at = Date.now();
  try {
    const d = await ft("stripPrint", INV_PRINT_LONG_SIDE_PX);
    if (s !== cur) return;
    inv.img = barOf(d, b.width, d.rows, b.height);
    inv.key = k;
  } catch (e) {
    if (!previewStreaming) {
      st(plainAfterLog("invert", e, textForUser(e, "the strip could not be drawn")), 1);
      inv.refused = 1;
    }
  } finally {
    inv.busy = 0;
  }
  if (s === cur) drawStrip();
}
