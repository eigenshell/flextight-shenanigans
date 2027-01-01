// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

function mpSay(text, isError) {
  const say = $("mp-say");
  say.textContent = text;
  say.classList.toggle("err", !!isError);
  say.classList.toggle("note", !isError);
}

const MP_IMPORTED_LINE = /^# motor positions file ?([^\n]*)/;
const MP_FROM_SCANNER_LINE = /^# motor positions in scanner /;

function mpFocusCurveSource(focusTxtOrNull) {
  if (focusTxtOrNull === null) return "built-in";
  if (MP_FROM_SCANNER_LINE.test(focusTxtOrNull)) return "the motor positions read from the scanner";
  const imported = MP_IMPORTED_LINE.exec(focusTxtOrNull);
  if (!imported) return "this scanner's fit";
  return "imported from motor positions file" + (imported[1] ? " " + imported[1] : "");
}

function mpShowSource(source) {
  $("mp-source").textContent = "In use: " + source + ".";
}

async function mpReadSource() {
  if (!ctl()) return mpShowSource("unknown (another device controls the scanner)");
  const r = await fetch("/api/focus.txt", { headers: H() }).catch(() => null);
  if (r && r.status === 404) return mpShowSource(mpFocusCurveSource(null));
  if (r && r.ok) return mpShowSource(mpFocusCurveSource(await r.text()));
  mpShowSource("unknown (the scan server did not say)");
}

function mpIsForAnotherScanner(fileScannerId, connectedScannerId) {
  return !!fileScannerId && !!connectedScannerId && fileScannerId !== connectedScannerId;
}

async function mpReplaceLearnedFocus(carriedFocusmap) {
  let replaced = { ok: true };
  try {
    await api("/api/focusmap", { method: "DELETE" });
    if (carriedFocusmap) await api("/api/focusmap?store=1", { method: "PUT", body: carriedFocusmap });
  } catch (e) {
    replaced = { ok: false, why: plainAfterLog("focusmap", e, e.message) };
  }
  fm.ok = 0;
  await mapBoot().catch((e) => logSay("focusmap", e.message));
  return replaced;
}

const mpConnectedScannerId = () => api("/api/status").then((s) => s.scanner_id, () => null);

async function mpImport(file) {
  let imported;
  try {
    imported = await ft("motorPositionsImport", await file.text());
  } catch (e) {
    mpSay(e.message, true);
    return;
  }
  const connected = await mpConnectedScannerId();
  if (
    mpIsForAnotherScanner(imported.scanner_id, connected) &&
    !confirm("This motor positions file is for scanner " + imported.scanner_id + ", but scanner " + connected + " is connected. Import it anyway?")
  ) {
    mpSay("Import cancelled: the file is for scanner " + imported.scanner_id + ".");
    return;
  }
  const isOurExport = imported.focusmap !== null;
  if (imported.focus_txt) {
    try {
      await api("/api/focus.txt", { method: "PUT", body: imported.focus_txt });
    } catch (e) {
      mpSay(plainAfterLog("focus.txt", e, "the scan server did not save the focus curve: " + e.message), true);
      return;
    }
    mpShowSource(mpFocusCurveSource(imported.focus_txt));
    await ft("lens", imported.focus_txt).catch((e) => logSay("focus.txt", e.message));
  }
  const replaced = await mpReplaceLearnedFocus(imported.focusmap);
  const from = imported.scanner_id ? " from " + imported.scanner_id : "";
  if (!replaced.ok) {
    mpSay("Focus curve imported, but the focus map was not " + (isOurExport ? "restored: " : "cleared: ") + replaced.why, true);
    return;
  }
  if (!isOurExport) mpSay("Focus curve imported" + from + ".");
  else if (imported.focus_txt) mpSay("Focus curve and focus map restored" + from + ".");
  else mpSay("Focus map restored" + from + "; the export had no focus curve, so the current one stays.");
}

async function mpServerText(path, missingIsEmpty) {
  const r = await fetch(path, { headers: H() });
  if (r.ok) return r.text();
  if (missingIsEmpty && r.status === 404) return "";
  throw new Error(path + ": " + r.status);
}

function pageSaveText(name, text, type = "text/plain") {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([text], { type }));
  a.download = name;
  a.click();
  clockAfter(60000, () => URL.revokeObjectURL(a.href));
}

async function mpExport() {
  let exported;
  try {
    const [focusTxt, focusmap, connected] = await Promise.all([
      mpServerText("/api/focus.txt", true),
      mpServerText("/api/focusmap", false),
      mpConnectedScannerId(),
    ]);
    exported = await ft("motorPositionsExport", focusTxt, focusmap, connected || "");
  } catch (e) {
    mpSay(plainAfterLog("motor positions", e, "could not export: " + e.message), true);
    return;
  }
  const name = (exported.scanner_id.replace(/[^A-Za-z0-9._-]/g, "_") || "motor-positions") + ".txt";
  pageSaveText(name, exported.file);
  mpSay("Exported the focus curve and focus map as " + name + ".");
}

function mpSettingsBuild() {
  const host = $("settings") && $("settings").querySelector("section");
  if (!host || $("mp-set")) return;
  const d = document.createElement("div");
  d.id = "mp-set";
  d.innerHTML =
    '<div class="row"><b>Focus curve:</b><button id="mp-import">Import motor positions file</button>' +
    '<button id="mp-export">Export motor positions file</button>' +
    '<span id="mp-warn" class="note">This overrides learned settings.</span>' +
    '<input type="file" id="mp-file" accept=".txt,text/plain" hidden></div>' +
    '<p id="mp-source" class="note"></p>' +
    '<p id="mp-say" class="note">Sets the focus curve from the motor positions file FlexColor exports.</p>';
  host.append(d);
  mpReadSource();
  addEventListener("hashchange", () => location.hash === "#settings" && mpReadSource());
  $("mp-import").onclick = () => $("mp-file").click();
  $("mp-export").onclick = mpExport;
  $("mp-file").onchange = async () => {
    const f = $("mp-file").files[0];
    $("mp-file").value = "";
    if (f) await mpImport(f);
  };
}

mpSettingsBuild();
