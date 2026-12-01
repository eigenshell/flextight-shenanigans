// SPDX-License-Identifier: GPL-2.0-or-later
// The focus map (Sancho's focusmap.txt) and the live edge check.
// A part of the review screen: review.js lists the parts.
"use strict";

// the live edge check's marks on this strip (preview lines along) and
// the strips whose scans joined its history (edgeFollow)
const edgeMarks = [],
  edgeStrips = new Set();
// the focus map (Sancho's focusmap.txt, specs 2026-11-14, 2026-11-16
// and 2026-11-25): read once per page; the engine's copy is kept in step
// with every line this page PUTs. fmHolder: this scan's holder type
// (holderOf, "" while "auto" names none; holderSay)
const fm = { ok: 0, warn: "" };
let fmHolder = "";
// the page's local time as the engine takes it (qx_texts: a DNG's date,
// the focus map's day)
const localClock = () => {
  const d = new Date();
  return [d.getFullYear(), d.getMonth() + 1, d.getDate(), d.getHours(), d.getMinutes(), d.getSeconds()];
};
// Sancho's focus map into the engine (unreadable: empty) and its status:
// the engine's warning ("" none; an old holder id's rows kept, unused)
async function mapBoot() {
  if (fm.ok || !ctl()) return;
  const [t, s] = await Promise.all([
    get("/api/focusmap"),
    api("/api/focusmap/status").catch(() => null),
  ]);
  fm.warn = "";
  fm.warn = await ft("focusmapBoot", t || "", s);
  fm.ok = 1;
}
// a line into Sancho's map (the engine's copy has it already)
const mapPut = (line) =>
  api("/api/focusmap", { method: "PUT", body: line }).catch((e) =>
    fmSay("focus map: " + e.message),
  );
// the focus map's warnings, one per line, until the strip changes
function fmSay(m) {
  const el = $("fmw"),
    old = el.textContent ? el.textContent.split("\n") : [];
  if (!old.includes(m)) el.textContent = old.concat(m).join("\n");
}
// the live edge check (spec 2026-11-16, rule 3): a share window's own
// lines (its part 0, as they come) measured by the engine per 5 mm block
// (the holder mask's long edges, 10-90 % spread) against this holder +
// bucket's history; a block outside its 95 % band warned and marked on
// the strip (a warning only: drift, not its direction). A window that
// ended done: its in-band blocks join the history (the line PUT; the
// strip counted once: edgeStrips). Only a window not done when followed
// (a replay would join twice); one at a time in the engine (the box
// scans one)
function edgeFollow(j, td) {
  if (j.kind !== "share" || j.srv === "done" || !j.bucket || !j.body) return;
  const s = cur;
  let on = 0,
    bad = 0;
  td.on(async (e) => {
    if (s !== cur || bad || (e.p && e.p.crop)) return;
    try {
      if (e.ev === "lines") {
        if (!on) {
          const cal = e.p.cal();
          if (!cal) throw new Error("no calibration before the image");
          if (fmHolder) await ft("focusmapUse", fmHolder);
          await ft("edgeBegin", j.bucket, cal, e.p.head, j.body.window.y / 1000, meta || null);
          on = 1;
        }
        await edgeSay(j, await ft("edgeLines", e.b));
      } else if (e.ev === "end" && on) {
        await edgeSay(j, await ft("edgeEnd"));
        const line = await ft("edgeJoin", edgeStrips.has(s) ? 0 : 1);
        if (line) {
          edgeStrips.add(s);
          await mapPut(line);
        }
      }
    } catch (err) {
      bad = 1;
      fmSay(what(j) + ": edge check: " + err.message + " (not checked)");
    }
  });
}
// the blocks out of band: said and marked (preview lines along: at)
// (the engine's words: edgeSaid)
async function edgeSay(j, r) {
  const e = await ft("edgeSaid", what(j), r);
  for (const m of e.said) fmSay(m);
  edgeMarks.push(...e.marks);
  if (e.said.length) drawMarks();
}
