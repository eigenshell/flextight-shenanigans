// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const DF_STRIP = "determine-focus";
const DF_CROPS_A_REQUEST = 8;
const DF_CROPS_A_TASK = 12;
const DF_CANCELLED = "cancelled";
let dfRun = null;
folderByStrip.set(DF_STRIP, "Determine focus");

function dfSay(text, isError) {
  const say = $("df-say");
  say.textContent = text;
  say.classList.toggle("err", !!isError);
  say.classList.toggle("note", !isError);
}

const DF_SOURCES = [
  [/^$/, "the built-in focus curve"],
  [/^# motor positions in scanner /, "the focus stored in the scanner"],
  [/^# motor positions file/, "an imported motor positions file"],
];

async function dfSourceShow() {
  if (!ctl()) return;
  const curve = await storedFocusCurveOrEmpty().catch(() => null);
  if (curve === null) return;
  const [, source] = DF_SOURCES.find(([start]) => start.test(curve)) || [null, "the focus determined here"];
  $("df-source").textContent = "In use: " + source + ".";
}

function dfAllowButtons() {
  $("df-start").disabled = !!dfRun || !ctl() || lastQ.tasks.some((t) => !ended(t.state));
  $("df-cancel").hidden = !dfRun;
}

function dfStopIfCancelled(run) {
  if (run.signal.aborted) throw new Error(DF_CANCELLED);
}

function dfOnceTheTaskLeaves(run, id, states) {
  return new Promise((y) => {
    const check = () => {
      const task = lastQ.tasks.find((t) => t.id === id);
      if (!run.signal.aborted && (!task || states.includes(task.state))) return;
      removeEventListener(SANCHO_STATE_HANDLED, check);
      run.signal.removeEventListener("abort", check);
      y();
    };
    addEventListener(SANCHO_STATE_HANDLED, check);
    run.signal.addEventListener("abort", check);
    check();
  });
}

async function dfFollow(run, name, id) {
  run.taskIds.push(id);
  const { boot } = await api("/api/tasks"),
    td = SD.open({ strip: DF_STRIP, name, id, boot: boot || 0, live: 1, keep: false });
  run.signal.addEventListener("abort", () => SD.stop(td, DF_CANCELLED));
  dfStopIfCancelled(run);
  return td;
}

async function dfFindAFrame(run) {
  dfSay("Scanning a preview to find a frame.");
  const { id } = await postPreview(DF_STRIP, run.holder);
  run.previewId = id;
  const td = await dfFollow(run, "strip", id);
  let isBegun = false,
    refusal = null;
  td.onEachInTurnWithReplay(async (e) => {
    if (e.ev !== "lines" || refusal) return;
    try {
      if (!isBegun) {
        const cal = e.p.cal();
        if (!cal) throw new Error("the scanner sent no calibration");
        await ft("focusSweepPreviewBegin", cal, await partHeaderOrStandard(e.p.head), e.p.faul, run.isSlide);
        isBegun = true;
      }
      await ft("focusSweepPreviewFeed", e.b);
    } catch (err) {
      refusal = err;
      SD.stop(td, err.message);
    }
  });
  await td.doneWithItsReplay();
  dfStopIfCancelled(run);
  if (refusal) throw refusal;
  if (!td.ok) throw new Error(td.why);
  if (!isBegun) throw new Error("the preview held no picture");
  await SD.whenTheServerSaysTheTaskEnded(td.options);
  await ft("focusSweepPreviewEnd");
}

async function dfStartASweep(run, { scale, holder, window, crop }, offsets) {
  dfStopIfCancelled(run);
  const name = "focus" + run.taskIds.length,
    { id } = await post("/api/tasks", {
      strip: DF_STRIP, kind: "scan", name, window, focus: { sweep: offsets, crop }, frames: [1], then: "wait", holder,
    });
  return { id, scale, td: await dfFollow(run, name, id), cropCount: 0 };
}

async function dfAskForMore(run, task, offsets) {
  await dfOnceTheTaskLeaves(run, task.id, ["queued", "running"]);
  dfStopIfCancelled(run);
  await api("/api/tasks/" + task.id + "/focus", { method: "PUT", body: JSON.stringify({ sweep: offsets }) });
}

const dfOnceTheTaskEnded = (id) => SD.whenTheServerSaysTheTaskEnded({ id, boot: lastQ.boot || 0 });
async function dfTaskForget(id) {
  const { tasks } = await api("/api/tasks");
  if (tasks.some((t) => t.id === id)) await api("/api/tasks/" + id, { method: "DELETE" });
}

async function dfEndBeforeItsWindow(task) {
  await api("/api/tasks/" + task.id, { method: "DELETE" });
  await dfOnceTheTaskEnded(task.id);
  SD.drop(task.td);
}

async function dfMeasureCrops(run, task, offsets) {
  for (const offset of offsets) {
    const part = await task.td.part(++task.cropCount),
      cal = part && part.cal();
    dfStopIfCancelled(run);
    if (!cal) throw new Error(task.td.why || "a focus crop did not arrive");
    await ft("focusSweepAdd", offset, part.raw, cal, await partHeaderOrStandard(part.head), part.faul);
  }
}

async function dfFocusTxtFromThreeScales(run) {
  let task = null;
  for (;;) {
    const next = await ft("focusSweepNext");
    if (task && task.scale !== next.scale) {
      await dfEndBeforeItsWindow(task);
      task = null;
    }
    if (next.focus_txt) return next.focus_txt;
    dfSay("Finding focus at " + next.window.ppi + " ppi (" + (next.scale + 1) + " of 3).");
    for (let at = 0; at < next.offsets.length; at += DF_CROPS_A_REQUEST) {
      const offsets = next.offsets.slice(at, at + DF_CROPS_A_REQUEST);
      if (task && task.cropCount + offsets.length > DF_CROPS_A_TASK) {
        await dfEndBeforeItsWindow(task);
        task = null;
      }
      if (task) await dfAskForMore(run, task, offsets);
      else task = await dfStartASweep(run, next, offsets);
      await dfMeasureCrops(run, task, offsets);
    }
  }
}

async function dfUse(focusTxt) {
  await api("/api/focus.txt", { method: "PUT", body: focusTxt });
  await ft("lens", focusTxt);
  await ft("focusStripLoad", "");
  stripFocusPut("");
  estRedo();
}

async function dfLeaveNothingBehind(run) {
  const { tasks } = await api("/api/tasks");
  for (const { id, state } of tasks.filter((t) => run.taskIds.includes(t.id))) {
    if (!ended(state)) {
      await api("/api/tasks/" + id, { method: "DELETE" });
      await dfOnceTheTaskEnded(id);
    }
    const isKeptToSayWhichFilmIsIn = id === run.previewId;
    if (!isKeptToSayWhichFilmIsIn) await dfTaskForget(id);
  }
  await SD.removeStrip(DF_STRIP);
}

async function dfDetermine(run) {
  let isSaved = false;
  try {
    const { tasks } = await api("/api/tasks");
    for (const { id } of tasks.filter((t) => t.strip === DF_STRIP)) await api("/api/tasks/" + id, { method: "DELETE" });
    await dfFindAFrame(run);
    const nowKnownScanner = await connectedScannerId();
    await ft("focusSweepBegin", await storedFocusCurveOrEmpty(), nowKnownScanner || "");
    const focusTxt = await dfFocusTxtFromThreeScales(run);
    dfStopIfCancelled(run);
    $("df-cancel").disabled = true;
    isSaved = true;
    await dfUse(focusTxt);
    dfSay("Focus determined: the new focus curve is in use.");
  } catch (e) {
    if (run.signal.aborted) dfSay("Cancelled: the focus curve is unchanged.");
    else if (isSaved) dfSay(plainAfterLog("determine focus", e, "Focus: " + e.message), true);
    else dfSay(plainAfterLog("determine focus", e, "Focus not determined: " + e.message + ". The focus curve is unchanged."), true);
  } finally {
    await scannerSettingsReadAgainForNewSettings().then(dfSourceShow).catch((e) => logSay("focus.txt", e.message));
    await dfLeaveNothingBehind(run).catch((e) => logSay("determine focus", "not all cleared: " + e.message, NO_SCAN_LOG));
  }
}

async function dfHolderPicked() {
  const select = $("holder");
  const refusal = select.options.length ? "" : await holdersShow();
  if (!select.value) throw new Error(refusal || select.selectedOptions[0].textContent);
  return select.value;
}

async function dfStart() {
  if (dfRun) return;
  if (startingScan) return dfSay(A_SCAN_IS_STARTING, true);
  const cancel = new AbortController(),
    run = (dfRun = { signal: cancel.signal, taskIds: [], previewId: 0, holder: "", isSlide: false });
  startingScan = true;
  $("df-cancel").disabled = false;
  $("df-cancel").onclick = () => {
    $("df-cancel").disabled = true;
    cancel.abort();
  };
  dfAllowButtons();
  addButtonShow();
  try {
    await boot();
    run.holder = await dfHolderPicked();
    const film = ems.find((e) => e.id === ($("em").value || ls("em")));
    run.isSlide = !!film && film.mode === "slide";
    await tasksOfTheFreeScanner();
    dfStopIfCancelled(run);
    await untilDone(dfDetermine(run), "it is determining focus", DF_STRIP);
  } catch (e) {
    dfSay(run.signal.aborted ? "Cancelled: the focus curve is unchanged." : plainAfterLog("determine focus", e, e.message), !run.signal.aborted);
  } finally {
    dfRun = null;
    startingScan = false;
    dfAllowButtons();
    addButtonShow();
    showTheFramesOfTheReview();
  }
}

function dfSettingsBuild() {
  const host = $("settings") && $("settings").querySelector("section");
  if (!host || $("df-set")) return;
  const d = document.createElement("div");
  d.id = "df-set";
  d.innerHTML =
    '<div class="row"><b>Focus:</b><button id="df-start">Determine focus</button><button id="df-cancel" hidden>Cancel</button></div>' +
    '<p id="df-say" class="note">Put in a 35 mm holder with film that has a picture on it. The scanner then finds the sharpest focus at three resolutions.</p>' +
    '<p id="df-source" class="note"></p>';
  host.append(d);
  $("df-start").onclick = dfStart;
  dfAllowButtons();
  dfSourceShow();
}

dfSettingsBuild();
addEventListener("hashchange", () => {
  if (location.hash !== "#settings") return;
  dfAllowButtons();
  dfSourceShow();
});
addEventListener(SANCHO_STATE_HANDLED, dfAllowButtons);
