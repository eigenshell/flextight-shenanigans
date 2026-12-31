// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function get(path, asBytes) {
  const response = await fetchSayingWhyNot(path, { headers: H() });
  if (!response.ok) {
    scanLogRequestFailed("GET", path, response.status, response.status + " " + response.statusText);
    return null;
  }
  return asBytes ? new Uint8Array(await response.arrayBuffer()) : response.text();
}
async function scanNew(ppi, holder, emulsion, jpeg) {
  const d = new Date(),
    created = [d.getFullYear(), d.getMonth() + 1, d.getDate(), d.getHours(), d.getMinutes(), d.getSeconds()];
  return ft("scanNew", { created, sancho: (await api("/api/status")).version, holder, ppi, jpeg, emulsion });
}
const SCAN_SERVER_OLDER_THAN_THIS_PAGE = "the scan server is older than this page: update it";
async function postPreview(strip, holder) {
  scansWhosePreviewWePosted.add(strip);
  try {
    return await post("/api/tasks", { strip, kind: "preview", name: "strip", then: "wait", holder });
  } catch (e) {
    throw e.message === 'unknown key "holder"' ? new Error(SCAN_SERVER_OLDER_THAN_THIS_PAGE) : e;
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
async function holdersShow(select = $("holder")) {
  select.innerHTML = "";
  select.disabled = false;
  try {
    const hs = await holdersFromTheScanServer();
    select.replaceChildren(new Option("Autodetect", "auto"), ...hs.map((h) => new Option(h.label || h.name, h.name)));
    return "";
  } catch (e) {
    const said = holdersRefusalSaid(e);
    select.replaceChildren(new Option(said, ""));
    select.disabled = true;
    return said;
  }
}
const RECENT_SCANS_MAX = 8;
async function foldersLastScannedFirst() {
  const folders = (await libFoldersLastNameFirst()).folders.map(({ name }) => ({ name, latest: null })),
    startedAt = ({ latest }) => (latest.scan ? latest.scan.created : "");
  await libEachFewAtATime(folders, async (folder) => {
    folder.latest = await libLatest(folder.name).catch((e) => ({ state: "broken", why: libErr(e) }));
  });
  return folders.sort((a, b) => (startedAt(a) < startedAt(b) ? 1 : startedAt(a) > startedAt(b) ? -1 : 0));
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
  const folders = await foldersLastScannedFirst();
  tb.innerHTML = folders.length ? "" : '<tr><td colspan="3" class="note">no scans yet</td></tr>';
  for (const { name: id, latest: r } of folders.slice(0, RECENT_SCANS_MAX)) {
    const a = document.createElement("a"),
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
  return folders.map(({ name }) => name);
}
const probeOn = () => ls("focusProbeBeforeScan") === "1",
  skipDevelopment = () => canDevelop === false || ls("skipDevelopment") === "1";
toggleSet($("probe"), probeOn());
toggleWire($("probe"), (on) => ls("focusProbeBeforeScan", on ? "1" : "0"));
toggleSet($("skipdev"), skipDevelopment());
toggleWire($("skipdev"), (on) => ls("skipDevelopment", on ? "1" : "0"));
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
  let runningFolder = "";
  try {
    const running = (await api("/api/tasks")).tasks.find((x) => x.state === "running" && x.strip !== DF_STRIP);
    if (running) runningFolder = (await libPlace(running.strip).catch(() => ({ folder: running.strip }))).folder;
  } catch (e) {
    runningFolder = "";
  }
  if (holdersRefusal) st(holdersRefusal, 1);
  const continueStrip = runningFolder || (ids.includes(ls("last")) ? ls("last") : ids[0]);
  $("cont").innerHTML = continueStrip
    ? (runningFolder ? "scanning" : "continue") + ' <a href="#s=' + encodeURIComponent(continueStrip) + '">' +
      continueStrip + "</a>"
    : "";
}
$("em").onchange = () => ls("em", $("em").value);
