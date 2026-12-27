// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const holderOf = () => scanFacts().holder;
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
    return st("holder: " + textForUser(e, "it could not be worked out: " + pressToPreviewAgain()), e);
  }
  if (!d || s !== cur || !openScan) return;
  const sc = openScan,
    decided = { ...h, type: d.type, code: d.code, note: d.note };
  let facts;
  try {
    facts = await scanRule("facts", { scan: { ...sc, holder: decided } });
  } catch (e) {
    return st("holder: " + textForUser(e, "it could not be worked out: " + pressToPreviewAgain()), e);
  }
  if (s !== cur || openScan !== sc) return;
  h.type = d.type;
  h.code = d.code;
  h.note = d.note;
  scanLog(s, "holder.decided", { choice: h.choice, type: d.type, code: d.code, note: d.note });
  factsByScan.set(sc, facts);
  holderSay();
  await frameResolutionsRead();
  if (s === cur && openScan === sc && sel) frameCtrls(sel);
  scanSave();
}
