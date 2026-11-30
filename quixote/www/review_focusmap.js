// SPDX-License-Identifier: GPL-2.0-or-later
// The focus map (Sancho's focusmap.txt) and the live edge check.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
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
const ymd = () => {
  const d = new Date();
  return d.getFullYear() * 10000 + (d.getMonth() + 1) * 100 + d.getDate();
};
async function mapBoot() {
  if (fm.ok || !ctl()) return;
  const [t, s] = await Promise.all([
    get("/api/focusmap"),
    api("/api/focusmap/status").catch(() => null),
  ]);
  fm.warn = "";
  try {
    await ft("focusmapLoad", t || "");
  } catch (e) {
    await ft("focusmapLoad", "");
    fm.warn = "focus map unreadable (" + e.message + "): treated as empty";
  }
  // keys that are no holder type (an old holder id): kept, never used
  const old = await ft("focusmapUnknown");
  if (old.length)
    fm.warn = "focus map: rows of " + old.join(", ") + " (not a holder type): kept, unused";
  fm.ok = 1;
  if (s && s.state === "missing" && !s.records)
    fm.warn = "no focus map: first strips will sweep";
  if (s && s.state === "corrupt")
    fm.warn =
      "focus map corrupt (kept as focusmap.txt.bad): starting empty, first strips will sweep";
  if (s && s.store_failed)
    fm.warn = "focus map not saved to flash: retried at the next job end";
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
        edgeSay(j, await ft("edgeLines", e.b));
      } else if (e.ev === "end" && on) {
        edgeSay(j, await ft("edgeEnd"));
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
function edgeSay(j, r) {
  for (const b of r.blocks) {
    if (b.verdict !== "out") continue;
    fmSay(
      what(j) +
        ": the holder's edge at " +
        b.mm[0] +
        "-" +
        b.mm[1] +
        " mm is out of its usual sharpness (spread " +
        b.spread.toFixed(1) +
        " um, band " +
        r.low.toFixed(1) +
        "-" +
        r.high.toFixed(1) +
        "): focus may have drifted",
    );
    if (b.at) edgeMarks.push(b.at);
  }
  if (r.blocks.some((b) => b.verdict === "out")) drawMarks();
}
