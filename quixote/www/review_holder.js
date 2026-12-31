// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const UNRECOGNIZED_HOLDER = "unrecognized holder";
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
function isTheHolderUnrecognized() {
  const newest = newestPreviewOf(lastQ.tasks);
  return !!newest && newest.strip === cur && newest.state === "failed" && newest.reason === UNRECOGNIZED_HOLDER;
}
async function holdersShowToPreviewAgain() {
  const select = $("againholder");
  await holdersShow(select);
  if (openScan) select.value = openScan.holder.choice;
  retryButtonsShow();
}
let holderPicksInTurn = Promise.resolve();
function holderPick(choice) {
  const sc = openScan,
    picking = actionTaken("holder.chosen", { to: choice });
  return (holderPicksInTurn = holderPicksInTurn.then(async () => {
    const from = sc.holder.choice,
      holder = { ...sc.holder, choice, type: null, code: null, note: "" };
    try {
      const facts = await scanRule("facts", { scan: { ...sc, holder } });
      if (openScan !== sc) {
        picking.notDone({ from });
        return;
      }
      sc.holder = holder;
      factsByScan.set(sc, facts);
      picking.done({ from });
      scanLogSettingChanged(openScanId);
      holderSay();
      scanSave();
    } catch (e) {
      const refused = textForUser(e, "this holder could not be chosen: try again");
      picking.notDone({ from, refused });
      if (openScan !== sc) return;
      $("againholder").value = from;
      st(refused, 1);
    }
  }));
}
