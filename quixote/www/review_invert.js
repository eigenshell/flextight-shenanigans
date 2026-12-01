// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let inv = { on: 0, img: null, key: "", busy: 0, shown: 0, at: 0 };
const INV_PRINT_LONG_SIDE_PX = 1600,
  INV_REPRINT_EVERY_MS = 2000;
function invReset() {
  inv = { on: 0, img: null, key: "", busy: 0, shown: 0, at: 0 };
  const b = $("inv");
  if (b) {
    b.setAttribute("aria-pressed", "false");
    b.disabled = true;
  }
}
const invShown = () => !!(inv.on && inv.shown);
function invToggle() {
  inv.on = inv.on ? 0 : 1;
  $("inv").setAttribute("aria-pressed", inv.on ? "true" : "false");
  drawStrip();
}
async function invRender() {
  const s = cur,
    previewStreaming = !!pvOpen(),
    b = pvImg || liveBar.scannedRows,
    k = [s, scanStockId(), filmPaperKey, previewStreaming ? liveBar.line : "end"].join("|");
  if (!b || inv.busy || k === inv.key) return;
  if (previewStreaming && inv.img && Date.now() - inv.at < INV_REPRINT_EVERY_MS) return;
  inv.busy = 1;
  inv.at = Date.now();
  try {
    const d = await ft("stripPrint", INV_PRINT_LONG_SIDE_PX);
    if (s !== cur) return;
    inv.img = barOf(d, b.width, d.rows, b.height);
    inv.key = k;
  } catch (e) {
    if (!previewStreaming) {
      st("invert: " + e.message, 1);
      inv.on = 0;
      $("inv").setAttribute("aria-pressed", "false");
    }
  } finally {
    inv.busy = 0;
  }
  if (s === cur) drawStrip();
}
