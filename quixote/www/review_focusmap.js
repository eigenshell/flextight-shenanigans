// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const edgeMarks = [];
const fm = { ok: 0, warn: "" };
let focusMapHolderType = "";
const localClock = () => {
  const d = new Date();
  return [d.getFullYear(), d.getMonth() + 1, d.getDate(), d.getHours(), d.getMinutes(), d.getSeconds()];
};
async function mapBoot() {
  if (fm.ok || !ctl()) return;
  const [t, s] = await Promise.all([
    get("/api/focusmap"),
    api("/api/focusmap/status").catch(() => null),
  ]);
  fm.warn = "";
  fm.warn = await ft("focusmapBoot", t || "", s);
  estRedo();
  fm.ok = 1;
}
const putLineTheEnginesMapAlreadyHas = (line) =>
  api("/api/focusmap", { method: "PUT", body: line }).catch((e) =>
    fmSay("focus map: " + e.message),
  );
function fmSay(m) {
  const el = $("fmw"),
    old = el.textContent ? el.textContent.split("\n") : [];
  if (!old.includes(m)) el.textContent = old.concat(m).join("\n");
}
function edgeFollow(j, td, checks) {
  const s = cur;
  let edgeBegun = 0,
    bad = 0;
  td.onEachInTurnWithReplay(async (e) => {
    if (s !== cur || bad || (e.p && e.p.crop)) return;
    const edge = (await checks).edge;
    if (!edge) return;
    try {
      if (e.ev === "lines") {
        if (!edgeBegun) {
          const cal = e.p.cal();
          if (!cal) throw new Error("the scanner sent no calibration: scan again");
          if (focusMapHolderType) await ft("focusmapUse", focusMapHolderType);
          estRedo();
          await ft("edgeBegin", edge.bucket, cal, e.p.head, edge.along_mm, meta || null);
          edgeBegun = 1;
        }
        await edgeSay(j, await ft("edgeLines", e.b));
      } else if (e.ev === "end" && edgeBegun) {
        await edgeSay(j, await ft("edgeEnd"));
        const line = await ft("edgeJoinStrip", s);
        if (line) {
          estRedo();
          await putLineTheEnginesMapAlreadyHas(line);
        }
      }
    } catch (err) {
      bad = 1;
      fmSay(what(j) + ": edge check: " + textForUser(err, "it could not run") + " (not checked)");
    }
  });
}
async function edgeSay(j, r) {
  const e = await ft("edgeSaid", what(j), r);
  for (const m of e.said) fmSay(m);
  edgeMarks.push(...e.marks);
  if (e.said.length) drawMarks();
}
