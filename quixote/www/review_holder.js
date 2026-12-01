// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const holderOf = () =>
  !openScan ? "" : openScan.holder.type || (openScan.holder.choice !== "auto" ? openScan.holder.choice : "");
function holderSay() {
  focusMapHolderType = holderOf();
  if (openScan && openScan.holder.note) st("holder: " + openScan.holder.note, 1);
}
async function holderCheck() {
  const s = cur;
  if (!openScan) return;
  const h = openScan.holder;
  let d;
  try {
    d = await ft("holderDecideEnd", h.choice, (streamedPreview.td && streamedPreview.td.lastEndText) || "");
  } catch (e) {
    return st("holder: " + e.message, 1);
  }
  if (!d || s !== cur || !openScan) return;
  h.type = d.type;
  h.code = d.code;
  h.note = d.note;
  holderSay();
  scanSave();
}
