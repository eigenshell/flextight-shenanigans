// SPDX-License-Identifier: GPL-2.0-or-later
// The landing page's parts that first paint does without (index.html is
// the first packet): the scan's new scan.json, the recent scans and the
// focus peek switch. index.html loads it deferred (it runs before
// DOMContentLoaded, so before route), sharing its globals.
"use strict";

// a GET of p with the session's token -> its text (bin: its bytes);
// null when refused
async function get(p, bin) {
  const r = await fetch(p, { headers: H() });
  if (!r.ok) return null;
  return bin ? new Uint8Array(await r.arrayBuffer()) : r.text();
}
// a time as scan.json keeps it: local, "YYYY-MM-DDTHH:MM:SS"
function localTime(d) {
  const p = (n) => String(n).padStart(2, "0");
  return d.getFullYear() + "-" + p(d.getMonth() + 1) + "-" + p(d.getDate()) + "T" +
    p(d.getHours()) + ":" + p(d.getMinutes()) + ":" + p(d.getSeconds());
}
// SCAN's new scan: its scan.json (v4, library.js scanCheck) from the
// landing's choices (ppi, the holder picked, the film, the JPEG box) and
// the engine's and Sancho's versions; the rest is filled as it goes
async function scanNew(ppi, holder, stock, jpeg) {
  return {
    schema: SCAN_SCHEMA,
    created: localTime(new Date()),
    versions: { libft: await ft("version"), sancho: (await api("/api/status")).version },
    holder: { choice: holder, type: null, code: null, note: "" },
    ppi,
    jpeg,
    stock,
    look: "",
    proxy: null,
    detected: null,
    job: null,
    focus: null,
    frames: [],
  };
}
// the landing's recent scans (card E), newest first (their names sort by
// date), each its link; at most RECENT_MAX, each scan.json read once
const RECENT_MAX = 12;
async function recentShow() {
  const tb = $("recent"),
    row = (cells) => {
      const r = tb.insertRow();
      for (const c of cells) r.insertCell().append(c);
      return r;
    };
  await libBooted;
  if (!libWritable()) {
    tb.innerHTML = '<tr><td colspan="3" class="note">no library open (card C)</td></tr>';
    return [];
  }
  const s = (await libList(lib.dir)).get("scans"),
    ids = s && s.kind === "directory"
      ? [...(await libList(s))].filter(([, h]) => h.kind === "directory").map(([n]) => n)
      : [];
  ids.sort().reverse();
  tb.innerHTML = "";
  if (!ids.length) tb.innerHTML = '<tr><td colspan="3" class="note">no scans yet</td></tr>';
  for (const id of ids.slice(0, RECENT_MAX)) {
    const a = document.createElement("a"),
      r = await scanRead(id).catch((e) => ({ state: "broken", why: libErr(e) })),
      o = r.scan;
    a.href = "#s=" + encodeURIComponent(id);
    a.textContent = o ? o.created.replace("T", " ") : id;
    if (!o) {
      row([a, r.state + ": " + r.why, ""]);
      continue;
    }
    const em = ems.find((e) => e.id === o.stock);
    row([a, o.holder.type || o.holder.choice, em ? em.name : o.stock]);
  }
  return ids;
}
// the focus peek switch (spec 2026-11-16, rule 2) under the resolution
// picker: off by default, remembered per viewer (ls catches a refusing
// storage: then off)
const peekOn = () => ls("peek") === "1";
{
  const l = document.createElement("label");
  l.className = "note";
  l.innerHTML =
    '<input type="checkbox" id="peek"> Focus peek before scan <small>(recommended at higher ppi)</small>';
  $("res").after(l);
  $("peek").checked = peekOn();
  $("peek").onchange = () => ls("peek", $("peek").checked ? "1" : "0");
}
