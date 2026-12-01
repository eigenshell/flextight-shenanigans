// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function get(path, asBytes) {
  const response = await fetch(path, { headers: H() });
  if (!response.ok) return null;
  return asBytes ? new Uint8Array(await response.arrayBuffer()) : response.text();
}
async function scanNew(ppi, holder, stock, jpeg) {
  const d = new Date(),
    created = [d.getFullYear(), d.getMonth() + 1, d.getDate(), d.getHours(), d.getMinutes(), d.getSeconds()];
  return ft("scanNew", { created, sancho: (await api("/api/status")).version, holder, ppi, jpeg, stock });
}
const RECENT_SCANS_MAX = 12;
function sortScanIdsNewestFirst(scanIdsStartingWithDate) {
  return scanIdsStartingWithDate.sort().reverse();
}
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
  sortScanIdsNewestFirst(ids);
  tb.innerHTML = "";
  if (!ids.length) tb.innerHTML = '<tr><td colspan="3" class="note">no scans yet</td></tr>';
  for (const id of ids.slice(0, RECENT_SCANS_MAX)) {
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
const peekOn = () => ls("peek") === "1";
{
  const peekLabel = document.createElement("label");
  peekLabel.className = "note";
  peekLabel.innerHTML =
    '<input type="checkbox" id="peek"> Focus peek before scan <small>(recommended at higher ppi)</small>';
  $("res").after(peekLabel);
  $("peek").checked = peekOn();
  $("peek").onchange = () => ls("peek", $("peek").checked ? "1" : "0");
}
function pickRes(ppi) {
  choice.ppi = ppi;
  ls("ppi", "" + ppi);
  for (const b of $("res").children)
    b.setAttribute("aria-pressed", +b.dataset.ppi === ppi);
}
async function landing() {
  try {
    await boot();
    res = await ft("resolutions", PPI, dmaxNotMeasuredWhy);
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
  let ids = [];
  try {
    ids = await recentShow();
  } catch (e) {
    st("library: " + e.message, 1);
  }
  let runningStrip;
  try {
    runningStrip = ((await api("/api/tasks")).tasks.find((x) => x.state === "running") || {}).strip;
  } catch (e) {
    runningStrip = "";
  }
  const continueStrip = runningStrip || (ids.includes(ls("last")) ? ls("last") : ids[0]);
  $("cont").innerHTML = continueStrip
    ? (runningStrip ? "scanning" : "continue") + ' <a href="#s=' + encodeURIComponent(continueStrip) + '">' +
      continueStrip + "</a>"
    : "";
}
$("em").onchange = () => ls("em", $("em").value);
$("holder").onchange = () => ls("holder", $("holder").value);
$("scan").onclick = async () => {
  $("scan").disabled = true;
  try {
    if (!ctl()) throw new Error("another device controls the scanner (Take over)");
    const busyTask = (await api("/api/tasks")).tasks.find((x) => /running|waiting/.test(x.state));
    if (busyTask) throw new Error("the scanner is busy: " + busyTask.kind + " " + busyTask.strip);
    const name = await scanName(today()),
      wantsJpeg = $("oq-jpeg").checked;
    await scanWrite(name, await scanNew(choice.ppi, $("holder").value, $("em").value, wantsJpeg), true);
    cur = name;
    await redo(name, "strip");
    await post("/api/tasks", { strip: name, kind: "preview", name: "strip", then: "wait" });
    location.hash = "s=" + encodeURIComponent(name);
  } catch (e) {
    st(e.message, 1);
  } finally {
    outEnableScanWhenReady();
  }
};
