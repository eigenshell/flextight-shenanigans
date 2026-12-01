// SPDX-License-Identifier: GPL-2.0-or-later
// The landing page's parts that first paint does without (index.html is
// the first packet, under 14 KB): the landing filled (landing), its
// choices and SCAN, the scan's new scan.json, the recent scans and the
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
// SCAN's new scan: its scan.json (v4, library.js scanCheck) from the
// landing's choices (ppi, the holder picked, the film, the JPEG box),
// the local time now and Sancho's version: the engine's
// (qx_scan_record.c, with its own version); the rest is filled as it goes
async function scanNew(ppi, holder, stock, jpeg) {
  const d = new Date(),
    created = [d.getFullYear(), d.getMonth() + 1, d.getDate(), d.getHours(), d.getMinutes(), d.getSeconds()];
  return ft("scanNew", { created, sancho: (await api("/api/status")).version, holder, ppi, jpeg, stock });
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
// the choices: films, holders and resolutions from the engine,
// remembered per browser
function pickRes(ppi) {
  choice.ppi = ppi;
  ls("ppi", "" + ppi);
  for (const b of $("res").children)
    b.setAttribute("aria-pressed", +b.dataset.ppi === ppi);
}
// the landing filled (route() calls it): the engine's films, holders and
// resolutions with their Dmax, the focus map's warning, the recent scans
// and the scan to go on with
async function landing() {
  try {
    await boot();
    res = await ft("resolutions", PPI, dmaxWhy);
    const hs = await ft("holders");
    $("em").innerHTML = "";
    for (const e of ems) $("em").append(new Option(e.name, e.id));
    $("holder").innerHTML = "";
    $("holder").append(new Option("Autodetect (the holder's barcode)", "auto"));
    for (const h of hs) $("holder").append(new Option(h.label, h.name));
    $("res").innerHTML = "";
    for (const r of res) {
      const b = document.createElement("button");
      b.className = "res";
      b.dataset.ppi = r.ppi;
      // the engine's words (qx_texts)
      b.innerHTML = r.html;
      b.title = r.title;
      b.onclick = () => pickRes(r.ppi);
      $("res").append(b);
    }
    pickRes(+ls("ppi") || 1730);
    if (ls("em")) $("em").value = ls("em");
    if (ls("holder")) $("holder").value = ls("holder");
  } catch (e) {
    st("engine: " + e.message, 1);
  }
  try {
    await mapBoot();
    if (fm.warn) st(fm.warn, 1);
  } catch (e) {
    st("focus map: " + e.message, 1);
  }
  // the library's scans; the scan scanning now, else this browser's last
  // if the library has it, else its newest
  let ids = [];
  try {
    ids = await recentShow();
  } catch (e) {
    st("library: " + e.message, 1);
  }
  let r = "";
  try {
    r = ((await api("/api/tasks")).tasks.find((x) => x.state === "running") || {}).strip;
  } catch (e) {
    // Sancho not answering: no running scan to name
  }
  const last = r || (ids.includes(ls("last")) ? ls("last") : ids[0]);
  $("cont").innerHTML = last
    ? (r ? "scanning" : "continue") + ' <a href="#s=' + encodeURIComponent(last) + '">' +
      last + "</a>"
    : "";
}
$("em").onchange = () => ls("em", $("em").value);
$("holder").onchange = () => ls("holder", $("holder").value);
// SCAN: a new scan in the library (scans/<id>/ and its scan.json, the
// choices), its preview, the review screen. Sancho gets the id as its
// tasks' strip, a label: it stores nothing
$("scan").onclick = async () => {
  $("scan").disabled = true;
  try {
    if (!ctl()) throw new Error("another device controls the scanner (Take over)");
    const t = (await api("/api/tasks")).tasks.find((x) => /running|waiting/.test(x.state));
    if (t) throw new Error("the scanner is busy: " + t.kind + " " + t.strip);
    const name = await scanName(today()),
      j = $("oq-jpeg").checked;
    await scanWrite(name, await scanNew(choice.ppi, $("holder").value, $("em").value, j), true);
    cur = name;
    await redo(name, "strip");
    await post("/api/tasks", { strip: name, kind: "preview", name: "strip", then: "wait" });
    location.hash = "s=" + encodeURIComponent(name);
  } catch (e) {
    st(e.message, 1);
  } finally {
    outGate();
  }
};
