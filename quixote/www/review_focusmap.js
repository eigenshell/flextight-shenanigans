// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const edgeMarks = [],
  stripsJoinedEdgeHistory = new Set();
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
function edgeFollow(j, td) {
  if (j.kind !== "share" || j.srv === "done" || !j.bucket || !j.body) return;
  const s = cur;
  let edgeBegun = 0,
    bad = 0;
  td.onEachInTurnWithReplay(async (e) => {
    if (s !== cur || bad || (e.p && e.p.crop)) return;
    try {
      if (e.ev === "lines") {
        if (!edgeBegun) {
          const cal = e.p.cal();
          if (!cal) throw new Error("no calibration before the image");
          if (focusMapHolderType) await ft("focusmapUse", focusMapHolderType);
          estRedo();
          await ft("edgeBegin", j.bucket, cal, e.p.head, j.body.window.y / 1000, meta || null);
          edgeBegun = 1;
        }
        await edgeSay(j, await ft("edgeLines", e.b));
      } else if (e.ev === "end" && edgeBegun) {
        await edgeSay(j, await ft("edgeEnd"));
        const line = await ft("edgeJoin", stripsJoinedEdgeHistory.has(s) ? 0 : 1);
        if (line) {
          estRedo();
          stripsJoinedEdgeHistory.add(s);
          await putLineTheEnginesMapAlreadyHas(line);
        }
      }
    } catch (err) {
      bad = 1;
      fmSay(what(j) + ": edge check: " + err.message + " (not checked)");
    }
  });
}
async function edgeSay(j, r) {
  const e = await ft("edgeSaid", what(j), r);
  for (const m of e.said) fmSay(m);
  edgeMarks.push(...e.marks);
  if (e.said.length) drawMarks();
}
