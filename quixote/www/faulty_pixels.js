// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const FP_CHANNELS = [["r", 1, "red"], ["g", 2, "green"], ["b", 4, "blue"]];
const FP_EVERY_CHANNEL = 7;
const FP_TRY_LATER = [401, 403, 409];
const FP_SCAN_RUNS = "A scan is running: the list can be changed when it ends.";
const FP_VIEWER = "Another device controls the scanner: it can change the list.";
const FP_FROM_THE_NEXT_SCAN = "Changes apply from the next scan.";
const FP_MS_PER_DAY = 86400000;
const FP_MS_PER_MINUTE = 60000;
const FP_GOOD_PIXEL_STAYS_WITHIN = 5;
const fpMeasuredParts = new Set();
let fpState = null,
  fpMeasuredCount = 0,
  fpIsFolding = false,
  fpWasRunning = false,
  fpWasController = false,
  fpChangesInTurn = Promise.resolve();

const fpIsScanRunning = () => lastQ.tasks.some((t) => !ended(t.state));
const fpBits = (letters) => FP_CHANNELS.reduce((bits, [letter, bit]) => (letters.includes(letter) ? bits | bit : bits), 0);
const fpColours = (letters) => FP_CHANNELS.filter(([letter]) => letters.includes(letter)).map(([, , name]) => name).join(", ");
const fpToday = () => Math.floor((Date.now() - new Date().getTimezoneOffset() * FP_MS_PER_MINUTE) / FP_MS_PER_DAY);
const fpDate = (daySince1970) =>
  new Date(daySince1970 * FP_MS_PER_DAY).toLocaleDateString("en-GB", { day: "numeric", month: "long", year: "numeric", timeZone: "UTC" });
const fpName = (entry) => entry.pixel + " " + fpColours(entry.channels);

function fpWhySuggested({ jumps, largest, day }) {
  return "its dark level jumped " + jumps + " times, by up to " + largest + " units (a good pixel stays within " +
    FP_GOOD_PIXEL_STAYS_WITHIN + ")" + (day ? ", last on " + fpDate(day) : "");
}

async function fpGet(path, read) {
  const r = await fetch(path, { headers: H() });
  if (r.status === 404) return null;
  if (!r.ok) throw new Error(path + ": " + r.status);
  return read(r);
}

async function fpStored() {
  const [history, list, status] = await Promise.all([
    fpGet("/api/darklevels", async (r) => new Uint8Array(await r.arrayBuffer())),
    fpGet("/api/faulty.txt", (r) => r.text()),
    api("/api/status"),
  ]);
  return { history, list: list || "", scanner: status.scanner_id || "" };
}

function fpElement(tag, text, className = "") {
  const element = document.createElement(tag);
  element.textContent = text;
  element.className = className;
  return element;
}

function fpSay(text, isError) {
  const say = $("fp-say");
  say.textContent = text;
  say.classList.toggle("err", !!isError);
  say.classList.toggle("note", !isError);
}

function fpButton(text, entry, action) {
  const button = fpElement("button", text);
  button.dataset.action = action;
  button.setAttribute("aria-label", text + " pixel " + fpName(entry));
  button.onclick = () => fpChange(action, entry.pixel, fpBits(entry.channels));
  return button;
}

function fpRow(text, entry, ...buttons) {
  const row = fpElement("div", "", "row");
  row.style.marginBottom = "10px";
  row.append(fpElement("span", text), ...buttons.map(([label, action]) => fpButton(label, entry, action)));
  return row;
}

function fpWhyNotUsed() {
  if (!fpState) return "";
  if (fpState.list_of_another) {
    return "This list belongs to scanner " + fpState.list_of_another + ". Scanner " + fpState.scanner +
      " is connected, so neither the list nor its dark levels are used. Remove the pixels to start a list for this scanner.";
  }
  if (fpState.history_of_another) {
    return "The dark levels of earlier scans belong to scanner " + fpState.history_of_another +
      " and are not used. The next scan starts new ones for scanner " + fpState.scanner + ".";
  }
  return "";
}

function fpWhyDisabled() {
  if (!ctl()) return FP_VIEWER;
  return fpIsScanRunning() ? FP_SCAN_RUNS : "";
}

function fpAllowButtons() {
  if (!$("fp-set")) return;
  const why = fpWhyDisabled(),
    isOfAnother = !!(fpState && fpState.list_of_another);
  for (const button of $("fp-set").querySelectorAll("button")) {
    const isAllowedForAnother = button.dataset.action === "remove";
    button.disabled = !!why || !fpState || (isOfAnother && !isAllowedForAnother);
    button.title = why;
  }
  $("fp-pixel").disabled = $("fp-add").disabled;
  $("fp-when").textContent = why || FP_FROM_THE_NEXT_SCAN;
}

function fpMarkSetup(isSuggesting) {
  for (const link of document.querySelectorAll('[data-leads-to="#settings"]')) {
    const mark = link.querySelector(".fp-mark");
    if (mark && !isSuggesting) mark.remove();
    if (mark || !isSuggesting) continue;
    const added = fpElement("b", " ●", "fp-mark");
    added.style.cssText = "all:unset;color:var(--red);font-size:18px;line-height:0;vertical-align:-2px";
    added.setAttribute("role", "img");
    added.setAttribute("aria-label", "a faulty pixel is suggested");
    link.append(added);
  }
}

function fpShow() {
  fpMarkSetup(!!(fpState && fpState.suggested.length));
  if (!$("fp-set")) return;
  const { suggested, added, own } = fpState || { suggested: [], added: [], own: [] };
  $("fp-other").textContent = fpWhyNotUsed();
  $("fp-suggested").replaceChildren(...suggested.map((entry) =>
    fpRow("Pixel " + fpName(entry) + " looks faulty: " + fpWhySuggested(entry) + ". Add it to the list?",
      entry, ["Add", "add"], ["Ignore", "ignore"])));
  $("fp-added").replaceChildren(...added.map((entry) => fpRow(fpName(entry), entry, ["Remove", "remove"])));
  if (fpState && !added.length) $("fp-added").append(fpElement("p", "None.", "note"));
  $("fp-own").textContent = own.length
    ? own.map(fpName).join(" · ")
    : "No pixels seen in it yet. It is read with every scan at full resolution.";
  fpAllowButtons();
}

async function fpRefresh() {
  if (!ctl()) fpState = null;
  else {
    try {
      const { history, list, scanner } = await fpStored();
      fpState = await ft("faultyState", history, list, scanner);
    } catch (e) {
      fpState = null;
      if ($("fp-say")) fpSay(plainAfterLog("faulty pixels", e, "the list could not be read: " + e.message), true);
    }
  }
  fpShow();
}

const FP_DONE = { add: "added", remove: "removed", ignore: "ignored: it is not suggested again" };

function fpChange(action, pixel, channelBits) {
  fpChangesInTurn = fpChangesInTurn.then(async () => {
    try {
      const { list, scanner } = await fpStored(),
        changed = await ft("faultyChange", list, scanner, action, pixel, channelBits);
      await api("/api/faulty.txt", { method: "PUT", body: changed });
      if (action === "add") $("fp-pixel").value = "";
      fpSay("Pixel " + pixel + " " + FP_DONE[action] + ".");
    } catch (e) {
      fpSay(plainAfterLog("faulty pixels", e, e.message), true);
    }
    await fpRefresh();
  });
}

function fpAddTyped() {
  const typed = $("fp-pixel").value.trim();
  if (!/^\d{1,5}$/.test(typed)) return fpSay("Type the number of a CCD pixel.", true);
  const bits = FP_CHANNELS.reduce((sum, [letter, bit]) => sum | (toggleOn($("fp-" + letter)) ? bit : 0), 0);
  fpChange("add", +typed, bits);
}

function fpSettingsBuild() {
  const host = $("settings") && $("settings").querySelector("section");
  if (!host || $("fp-set")) return;
  const d = document.createElement("div");
  d.id = "fp-set";
  d.innerHTML =
    '<p><b>Faulty CCD pixels</b></p><p id="fp-other"></p><div id="fp-suggested"></div>' +
    '<div class="row"><b>Added by you:</b><input id="fp-pixel" inputmode="numeric" maxlength="5" size="8" aria-label="CCD pixel number" placeholder="CCD pixel">' +
    FP_CHANNELS.map(([letter, , name]) => '<button class="tog" id="fp-' + letter + '" aria-pressed="false">' + name + "</button>").join("") +
    '<button id="fp-add">Add</button></div><p id="fp-when" class="note"></p><p id="fp-say" class="note"></p><div id="fp-added"></div>' +
    '<p><b>The scanner\'s own table</b> <span class="note">(read-only)</span></p><p id="fp-own" class="note"></p>';
  host.append(d);
  $("fp-pixel").style.cssText = "font:700 13px var(--m);border:var(--b);background:var(--plate);color:var(--ink);min-height:44px;padding:6px 12px";
  for (const [letter] of FP_CHANNELS) toggleWire($("fp-" + letter), () => {});
  $("fp-add").onclick = fpAddTyped;
  fpAllowButtons();
}

async function fpFoldOnce() {
  const { history, list, scanner } = await fpStored(),
    folded = await ft("darkFold", history, list, scanner);
  if (folded.history.length) {
    const r = await fetch("/api/darklevels", { method: "PUT", headers: H(), body: folded.history });
    if (FP_TRY_LATER.includes(r.status)) return false;
    if (!r.ok) logSay("dark levels", "not stored: " + r.status);
  }
  await ft("darkForget", folded.count);
  fpMeasuredCount -= folded.count;
  return true;
}

async function fpFoldWhenNoScanRuns() {
  if (fpIsFolding) return;
  fpIsFolding = true;
  try {
    for (let failures = 0; fpMeasuredCount > 0 && ctl() && !fpIsScanRunning(); ) {
      const isFolded = await fpFoldOnce().catch((e) => (logSay("dark levels", e.message), false));
      if (isFolded) await fpRefresh();
      else await retryPause(failures++).p;
    }
  } finally {
    fpIsFolding = false;
  }
}

SD.onCalibration = async (td, part) => {
  const { id, boot, live } = td.options,
    key = boot + "." + id + "." + part.crop;
  if (!live || part.kv.bin !== "1" || fpMeasuredParts.has(key)) return;
  fpMeasuredParts.add(key);
  try {
    await ft("darkCollect", part.cal(), part.head, part.faul, boot, id, fpToday());
    fpMeasuredCount++;
  } catch (e) {
    logSay("dark levels", e.message);
  }
  fpFoldWhenNoScanRuns();
};

fpSettingsBuild();
addEventListener("hashchange", () => location.hash === "#settings" && fpRefresh());
addEventListener(SANCHO_STATE_HANDLED, () => {
  const isRunning = fpIsScanRunning(),
    isToRefresh = ctl() !== fpWasController || (fpWasRunning && !isRunning);
  fpWasController = ctl();
  fpWasRunning = isRunning;
  if (isToRefresh) fpRefresh();
  else fpAllowButtons();
  fpFoldWhenNoScanRuns();
});
