// SPDX-License-Identifier: GPL-2.0-or-later
// The holder the preview's barcode names, decided against the pick.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// what the preview read off the holder's barcode: its END record's
// holder_code (Sancho reads it, stream.js keeps the text: "770C", "none"
// or "unclear"; none sent: not read, the holder stays as it was),
// decided here from the pick (the engine's ft_decide_holder: for "auto"
// the holder it named; a note when there is something to say: the
// barcode disagrees with the pick, "auto" found none, or named a holder
// not supported yet) into the scan's holder (type, code, note). The
// holder type is the focus map's key: the one named, else the pick;
// "auto" with none named: no key, planning blocked
const holderOf = () =>
  !scan ? "" : scan.holder.type || (scan.holder.choice !== "auto" ? scan.holder.choice : "");
function holderSay() {
  fmHolder = holderOf();
  if (scan && scan.holder.note) st("holder: " + scan.holder.note, 1);
}
async function holderCheck() {
  const s = cur,
    m = ((sv.td && sv.td.end) || "").match(/\bholder_code=(\S+)/);
  if (!m || !scan) return;
  const h = scan.holder;
  let d;
  try {
    d = await ft("holderDecide", h.choice, m[1]);
  } catch (e) {
    return st("holder: " + e.message, 1);
  }
  if (s !== cur || !scan) return;
  h.type = d.type;
  h.code = d.code;
  h.note = d.note;
  holderSay();
  scanSave();
}
