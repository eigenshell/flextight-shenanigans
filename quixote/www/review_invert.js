// SPDX-License-Identifier: GPL-2.0-or-later
// Invert: the whole strip printed over the bar.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// Invert: the strip printed (the engine's preview science over the
// stream's rows: the print's emulsion, the whole strip's own balance,
// measured over every row in so far); off: the bar as scanned. While the
// preview streams it is printed again as rows come, at most every
// INV_EVERY ms (a print takes the worker about a second). key: what img
// was printed for (strip, emulsion, the rows or the end); at: when; a
// toggle keeps both (printed again only when the key moves)
let inv = { on: 0, img: null, key: "", busy: 0, shown: 0, at: 0 };
// the printed strip's px along (the bar shows ~1000 css px of it; a
// print of all ~4800 lines takes the worker seconds)
const INV_EDGE = 1600,
  INV_EVERY = 2000;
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
    open = !!pvOpen(),
    b = pvImg || lv.bar,
    k = [s, emOf(), filmKey, open ? lv.line : "end"].join("|");
  if (!b || inv.busy || k === inv.key) return;
  if (open && inv.img && Date.now() - inv.at < INV_EVERY) return;
  inv.busy = 1;
  inv.at = Date.now();
  try {
    const d = await ft("stripPrint", INV_EDGE);
    if (s !== cur) return;
    inv.img = barOf(d, b.width, d.rows, b.height);
    inv.key = k;
  } catch (e) {
    // while the preview streams: tried again with its next rows
    if (!open) {
      st("invert: " + e.message, 1);
      inv.on = 0;
      $("inv").setAttribute("aria-pressed", "false");
    }
  } finally {
    inv.busy = 0;
  }
  if (s === cur) drawStrip();
}
