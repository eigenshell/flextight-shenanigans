// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function get(path, asBytes) {
  const response = await fetch(path, { headers: H() });
  if (!response.ok) return null;
  return asBytes ? new Uint8Array(await response.arrayBuffer()) : response.text();
}
async function scanNew(ppi, holder, emulsion, jpeg) {
  const d = new Date(),
    created = [d.getFullYear(), d.getMonth() + 1, d.getDate(), d.getHours(), d.getMinutes(), d.getSeconds()];
  return ft("scanNew", { created, sancho: (await api("/api/status")).version, holder, ppi, jpeg, emulsion });
}
const SCAN_SERVER_OLDER_THAN_THIS_PAGE = "the scan server is older than this page: update it";
const isRefusedForAKeyOfThisPage = (e) =>
  !!e && (e.message === 'unknown key "holder"' || e.message === 'unknown key "frame_ppi"');
async function postPreview(strip, holder, framePpiOr0) {
  const body = { strip, kind: "preview", name: "strip", then: "wait", holder };
  if (framePpiOr0 > 0) body.frame_ppi = framePpiOr0;
  try {
    return await post("/api/tasks", body);
  } catch (e) {
    throw isRefusedForAKeyOfThisPage(e) ? new Error(SCAN_SERVER_OLDER_THAN_THIS_PAGE) : e;
  }
}
async function holdersFetchedAndLoaded() {
  const response = await fetch("/api/holders", { headers: H() });
  if (response.status === 404) throw new Error(SCAN_SERVER_OLDER_THAN_THIS_PAGE);
  if (!response.ok) throw new Error("the scan server's holders: " + response.status + " " + response.statusText);
  await ft("holdersLoad", await response.text());
  return ft("holders");
}
let holdersLoaded = null;
const holdersFromTheScanServer = () =>
  (holdersLoaded =
    holdersLoaded ||
    holdersFetchedAndLoaded().catch((e) => {
      holdersLoaded = null;
      throw e;
    }));
const holdersRefusalSaid = (e) =>
  e.message === SCAN_SERVER_OLDER_THAN_THIS_PAGE
    ? e.message
    : plainAfterLog("holders", e, "the scan server's holders could not be read: reload the page");
async function holdersShow() {
  const select = $("holder");
  select.innerHTML = "";
  select.disabled = false;
  try {
    const hs = await holdersFromTheScanServer();
    select.append(new Option("Autodetect", "auto"));
    for (const h of hs) select.append(new Option(h.label || h.name, h.name));
    return "";
  } catch (e) {
    const said = holdersRefusalSaid(e);
    select.append(new Option(said, ""));
    select.disabled = true;
    return said;
  }
}
const RECENT_SCANS_MAX = 8;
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
    tb.innerHTML = '<tr><td colspan="3" class="note">no library open (the Library card)</td></tr>';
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
    const em = ems.find((e) => e.id === o.emulsion);
    row([a, o.holder.type || o.holder.choice, em ? em.name : o.emulsion]);
  }
  return ids;
}
const probeOn = () => ls("focusProbeBeforeScan") === "1",
  skipDevelopment = () => canDevelop === false || ls("skipDevelopment") === "1";
toggleSet($("probe"), probeOn());
toggleWire($("probe"), (on) => ls("focusProbeBeforeScan", on ? "1" : "0"));
toggleSet($("skipdev"), skipDevelopment());
toggleWire($("skipdev"), (on) => ls("skipDevelopment", on ? "1" : "0"));
function pressRes(ppi) {
  choice.ppi = ppi;
  for (const b of $("res").children)
    b.setAttribute("aria-pressed", +b.dataset.ppi === ppi);
}
function pickRes(ppi) {
  ls("ppi", "" + ppi);
  pressRes(ppi);
}
const handPickedHolder = () => ($("holder").value === "auto" ? "" : $("holder").value);
async function resShow() {
  const shown = await ft("resolutions", PPI, dmaxNotMeasuredWhy, handPickedHolder());
  $("res").innerHTML = "";
  for (const r of shown) {
    const b = document.createElement("button");
    b.className = "res";
    b.dataset.ppi = r.ppi;
    b.innerHTML = r.html;
    b.title = r.title;
    b.onclick = () => pickRes(r.ppi);
    $("res").append(b);
  }
  const wanted = +ls("ppi") || 1730,
    atOrUnder = shown.filter((r) => r.ppi <= wanted).map((r) => r.ppi);
  pressRes(atOrUnder.length ? Math.max(...atOrUnder) : wanted);
}
async function landing() {
  try {
    await boot();
    await developAsk();
    if (canDevelop) $("skipdev").disabled = false;
    else {
      toggleSet($("skipdev"), true);
      $("skipdev").title = "Enable WebGPU to develop images";
      $("webgpuhow").href = WEBGPU_HOWTO_URL;
      $("webgpuhow").hidden = false;
    }
    $("em").innerHTML = "";
    for (const e of ems) $("em").append(new Option(e.name, e.id));
    const startFilm = ls("em") || new URLSearchParams(location.search).get("film");
    if (startFilm && ems.some((e) => e.id === startFilm)) $("em").value = startFilm;
  } catch (e) {
    st(plainAfterLog("engine", e, "the page could not start: reload it"), 1);
  }
  const holdersRefusal = await holdersShow();
  try {
    await resShow();
  } catch (e) {
    st(plainAfterLog("engine", e, "the page could not start: reload it"), 1);
  }
  if (holdersRefusal) st(holdersRefusal, 1);
  try {
    await mapBoot();
    if (fm.warn) st(fm.warn, 1);
  } catch (e) {
    st(plainAfterLog("focusmap", e, "the scanner's focus settings could not be read"), 1);
  }
  let ids = [];
  try {
    ids = await recentShow();
  } catch (e) {
    st("library: " + libErr(e), 1);
  }
  let runningStrip;
  try {
    runningStrip = ((await api("/api/tasks")).tasks.find((x) => x.state === "running") || {}).strip;
  } catch (e) {
    runningStrip = "";
  }
  if (holdersRefusal) st(holdersRefusal, 1);
  const continueStrip = runningStrip || (ids.includes(ls("last")) ? ls("last") : ids[0]);
  $("cont").innerHTML = continueStrip
    ? (runningStrip ? "scanning" : "continue") + ' <a href="#s=' + encodeURIComponent(continueStrip) + '">' +
      continueStrip + "</a>"
    : "";
}
$("holder").onchange = () => resShow().catch((e) => st(textForUser(e, "the resolutions could not be listed: reload the page"), 1));
$("em").onchange = () => ls("em", $("em").value);
$("scan").onclick = async () => {
  $("scan").disabled = true;
  try {
    await developAsk();
    if (!ctl()) throw new Error("another device controls the scanner (Take over)");
    if (!$("holder").value) throw new Error($("holder").selectedOptions[0].textContent);
    const busyTask = (await api("/api/tasks")).tasks.find((x) => /running|waiting/.test(x.state));
    if (busyTask) throw new Error("the scanner is busy with " + busyTask.strip);
    const name = await scanName(today()),
      wantsJpeg = !skipDevelopment();
    await scanWrite(name, await scanNew(choice.ppi, $("holder").value, $("em").value, wantsJpeg), true);
    cur = name;
    await redo(name, "strip");
    await postPreview(name, $("holder").value, choice.ppi);
    location.hash = "s=" + encodeURIComponent(name);
  } catch (e) {
    st(textForUser(e, "the scan could not be started: try again"), 1);
  } finally {
    outEnableScanWhenReady();
  }
};
