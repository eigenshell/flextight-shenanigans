// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let inv = { flipped: 0, refused: 0, img: null, key: "", busy: 0, shown: 0, at: 0, trailing: null, toggling: null };
const INV_PRINT_LONG_SIDE_PX = 1600,
  INV_REPRINT_EVERY_MS = 2000;
function invReset() {
  if (inv.toggling) inv.toggling.notDone();
  inv = { flipped: 0, refused: 0, img: null, key: "", busy: 0, shown: 0, at: 0, trailing: null, toggling: null };
}
const negativesPrintedSlidesAsScanned = () => (slideOf() ? 0 : 1),
  invOn = () => (inv.refused ? 0 : negativesPrintedSlidesAsScanned() ^ inv.flipped),
  invAvailable = () => !!(pvOk && (pvImg || (liveBar.scannedRows && liveBar.line))),
  invShown = () => !!(invOn() && inv.shown);
const stripShownAs = (isPrinted) => (isPrinted ? "printed" : "as scanned");
function invToggle() {
  if (inv.toggling) inv.toggling.notDone();
  const isPrintedNow = invShown();
  inv.flipped ^= 1;
  inv.refused = 0;
  const isPrintAsked = !!invOn(),
    isPrintComing = isPrintAsked && invAvailable();
  inv.toggling = actionTaken("view.invert", { from: stripShownAs(isPrintedNow), to: stripShownAs(isPrintAsked) });
  if (!isPrintComing) invToggleEnds(isPrintedNow);
  inv.at = 0;
  drawStrip();
}
function invToggleEnds(isDone, refused) {
  if (!inv.toggling) return;
  if (isDone) inv.toggling.done();
  else inv.toggling.notDone({ refused });
  inv.toggling = null;
}
async function invRender() {
  const s = cur,
    previewStreaming = !!pvOpen(),
    b = pvImg || liveBar.scannedRows,
    n = sel,
    k = [s, scanStockId(), paperOf(n), previewStreaming ? liveBar.line : "end"].join("|");
  if (!b || inv.busy || k === inv.key) return;
  if (previewStreaming && Date.now() - inv.at < INV_REPRINT_EVERY_MS) {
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
    const d = await ft("stripPrint", INV_PRINT_LONG_SIDE_PX, n);
    if (s !== cur) return;
    inv.img = barOf(d, b.width, d.rows, b.height);
    inv.key = k;
  } catch (e) {
    if (!previewStreaming) {
      const refused = plainAfterLog("invert", e, textForUser(e, "the strip could not be drawn"));
      st(refused, 1);
      inv.refused = 1;
      if (s === cur) invToggleEnds(false, refused);
    }
  } finally {
    inv.busy = 0;
  }
  if (s === cur) drawStrip();
}
