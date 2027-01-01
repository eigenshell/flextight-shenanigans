// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const MC_FLEXCOLOR_NAMED_WITHOUT_A_LINK_AS_NO_DOWNLOAD_URL_IS_VERIFIED =
  "No FlexColor? Hasselblad gives it away free; every FlexColor from " +
  "3.6.6 to 4.8.13 carries the same MICROCOD.3XX.";
const MC_SEND_IS_NOT_TRIED_ON_A_REAL_SCANNER =
  "Restart the scanner and send it the stored microcode?\n\n" +
  "This has not been tried on a real scanner yet, only on a simulated one. " +
  "Take the film holder out first and stay beside the scanner: its motors move as after a power-up. " +
  "If it does not come back, switch it off, wait 10 seconds and switch it on.";
const MC_LOCKED_BY_A_JOB = "A scan or another scanner job is queued or running: a microcode can be uploaded once none is left.";
const MC_LOCKED_BY_AN_UPLOAD = "A microcode is being uploaded: another one can be uploaded once that ends.";

let mcLastStatusOrNull = null;
let mcStepShowing = false;
let mcFinishStep = () => {};
let mcLastCheckedBytes = null;
let mcLastPhrase = "";
let mcIsSending = false;
let mcRiskPhraseCheck = () => {};
let mcAsksStarted = 0;
let mcNewestAskAnswered = 0;

function mcHold() {
  return mcStepShowing;
}

function mcSayer(element) {
  return (text, isError) => {
    element.textContent = text;
    element.classList.toggle("err", !!isError);
    element.classList.toggle("note", !isError);
  };
}

function mcWhyLocked() {
  const isScannerTakingOne = !!mcLastStatusOrNull && mcLastStatusOrNull.outcome === "wait";
  if (mcIsSending || isScannerTakingOne) return MC_LOCKED_BY_AN_UPLOAD;
  return fpIsScanRunning() ? MC_LOCKED_BY_A_JOB : "";
}

function mcLockShow() {
  const why = mcWhyLocked();
  for (const button of document.querySelectorAll("#mc-pick,#mc-again,#mc-replace")) {
    button.disabled = !!why;
    button.title = why;
  }
  for (const note of document.querySelectorAll(".mc-why")) note.textContent = why;
  mcSendLockShow(why);
  mcRiskPhraseCheck();
}

function mcSendLockShow(whyLocked) {
  const button = $("mc-send");
  if (!button) return;
  const whyNotSend = !whyLocked && mcLastStatusOrNull ? mcLastStatusOrNull.why_not_send : "";
  button.disabled = !!whyLocked || !!whyNotSend || !mcLastStatusOrNull;
  button.title = whyLocked || whyNotSend;
  $("mc-send-why").textContent = whyNotSend;
}

function mcSendingIs(isSending) {
  mcIsSending = isSending;
  mcLockShow();
}

const MC_STATUS_NOT_READ = "the scanner's microcode state could not be read: reload the page";
async function mcAsk() {
  const ask = ++mcAsksStarted;
  const r = await fetch("/setup/microcode", { headers: H() });
  if (!r.ok) throw new Error("scanner microcode: Scanner said " + r.status);
  const m = await r.json();
  const status = await ft("microcodeStatus", JSON.stringify(m));
  if (ask > mcNewestAskAnswered) {
    mcNewestAskAnswered = ask;
    mcLastStatusOrNull = status;
    mcSettingsShow();
    mcLockShow();
  }
  return status;
}

function mcNextMicrocodeChange() {
  return new Promise((resolve) => {
    const onChangeOrReopen = (e) => {
      if (e.type === "scanner:changed" && e.detail !== "microcode") return;
      removeEventListener("scanner:changed", onChangeOrReopen);
      removeEventListener("scanner:open", onChangeOrReopen);
      resolve();
    };
    addEventListener("scanner:changed", onChangeOrReopen);
    addEventListener("scanner:open", onChangeOrReopen);
  });
}

async function mcSettled(sayOrNull) {
  for (;;) {
    const changeSinceAsking = mcNextMicrocodeChange();
    try {
      const m = await mcAsk();
      if (m.outcome !== "wait") return m;
    } catch (e) {
      if (sayOrNull) sayOrNull(textForUser(e, MC_STATUS_NOT_READ) + "; asking again once Scanner says more…", true);
    }
    await changeSinceAsking;
  }
}

async function mcSend(bytes, say, phrase) {
  mcSendingIs(true);
  try {
    return await mcSendAndFollow(bytes, say, phrase);
  } finally {
    mcSendingIs(false);
  }
}

async function mcSendAndFollow(bytes, say, phrase) {
  say("sending it to Scanner…");
  const url = "/setup/microcode" + (phrase ? "?unverified=" + encodeURIComponent(phrase) : "");
  let r, j;
  try {
    r = await fetch(url, {
      method: "POST",
      headers: H({ "Content-Type": "application/octet-stream" }),
      body: bytes,
    });
    j = await r.json().catch(() => ({}));
  } catch (e) {
    say("Scanner: " + e.message, true);
    return false;
  }
  const sent = await ft("microcodeSent", r.status, JSON.stringify(j));
  if (!sent.accepted) {
    say(sent.refusal, true);
    return false;
  }
  mcLastCheckedBytes = bytes;
  mcLastPhrase = phrase;
  if (!sent.uploading) {
    await mcAsk().catch(() => {});
    say(sent.stored);
    return true;
  }
  say("uploading the microcode to the scanner (up to a minute)…");
  const m = await mcSettled(say);
  if (m.outcome === "runs") {
    say(sent.runs);
    return true;
  }
  say(m.failed_retry, true);
  return false;
}

async function mcSendStored(say) {
  if (!confirm(MC_SEND_IS_NOT_TRIED_ON_A_REAL_SCANNER)) return;
  mcSendingIs(true);
  try {
    await mcSendStoredAndFollow(say);
  } finally {
    mcSendingIs(false);
  }
}

async function mcSendStoredAndFollow(say) {
  say("restarting the scanner, then sending it the stored microcode (up to two minutes)…");
  let r, j;
  try {
    r = await fetch("/setup/microcode/send", { method: "POST", headers: H() });
    j = await r.json().catch(() => ({}));
  } catch (e) {
    say("Scanner: " + e.message, true);
    return;
  }
  const sent = await ft("microcodeSent", r.status, JSON.stringify(j));
  if (!sent.accepted) {
    say(sent.refusal, true);
    return;
  }
  const m = await mcSettled(say);
  if (m.last_failure || m.outcome !== "runs") say("not sent: " + (m.last_failure || "the scanner does not run its microcode"), true);
  else say("the scanner runs the stored microcode: " + m.version);
}

function mcAskTheRisk(where, check) {
  return new Promise((answer) => {
    const old = where.querySelector(".mc-risk");
    if (old) old.remove();
    const box = document.createElement("div");
    box.className = "mc-risk";
    box.innerHTML =
      '<p class="err"></p><p><code></code></p>' +
      '<div class="row"><input type="text" autocomplete="off" spellcheck="false" size="72">' +
      "<button disabled>Upload unverified firmware</button><button>Cancel</button></div>";
    const [warning, phrase] = box.querySelectorAll("p");
    warning.textContent = check.warning;
    phrase.querySelector("code").textContent = check.phrase;
    const typed = box.querySelector("input");
    const [send, cancel] = box.querySelectorAll("button");
    typed.oninput = mcRiskPhraseCheck = () => {
      send.title = mcWhyLocked();
      send.disabled = !!send.title || typed.value !== check.phrase;
    };
    const end = (isSent) => {
      mcRiskPhraseCheck = () => {};
      box.remove();
      answer(isSent);
    };
    send.onclick = () => end(typed.value === check.phrase);
    cancel.onclick = () => end(false);
    where.append(box);
    typed.focus();
  });
}

async function mcPicked(file, say, where) {
  let bytes, check;
  try {
    bytes = new Uint8Array(await file.arrayBuffer());
    check = await ft("microcodePicked", bytes, file.name);
  } catch (e) {
    say(file.name + ": " + textForUser(e, "this file could not be checked: pick it again"), true);
    return false;
  }
  if (check.result === "ok") return mcSend(bytes, say, "");
  if (check.result === "unverified") {
    say("");
    if (await mcAskTheRisk(where, check)) return mcSend(bytes, say, check.phrase);
    say("not sent: the unverified microcode stays on your computer", true);
    return false;
  }
  say(check.refusal, true);
  return false;
}

function mcBuild() {
  if ($("mc")) return;
  const m = document.createElement("main");
  m.id = "mc";
  m.hidden = true;
  m.innerHTML =
    '<section><h2>Scanner microcode</h2>' +
    "<p>The scanner waits for its microcode, as after every power-up. Scanner keeps a copy " +
    "once you hand it over and loads it by itself from then on.</p>" +
    "<p><b>Pick MICROCOD.3XX from your FlexColor install</b></p>" +
    "<table><tbody>" +
    "<tr><th>macOS</th><td>FlexColor.app/Contents/Resources/Firmware/MICROCOD.3XX" +
    '<br><span class="note">Finder: right-click FlexColor.app, Show Package Contents; ' +
    "if the file dialog does not open the app, drag the file onto this page</span></td></tr>" +
    "<tr><th>Windows</th><td>&lt;FlexColor folder&gt;\\Firmware\\MICROCOD.3XX" +
    '<br><span class="note">FlexColor 3.6.6: in the FlexColor folder itself</span></td></tr>' +
    "</tbody></table>" +
    '<p class="note" id="mc-get"></p>' +
    '<div class="row"><button id="mc-pick">Choose MICROCOD.3XX…</button>' +
    '<button id="mc-again" hidden>Try again</button>' +
    '<input type="file" id="mc-file" hidden></div><p class="note mc-why"></p>' +
    '<p id="mc-say" class="note"></p></section>';
  $("landing").before(m);
  $("mc-get").textContent = MC_FLEXCOLOR_NAMED_WITHOUT_A_LINK_AS_NO_DOWNLOAD_URL_IS_VERIFIED;
  const say = mcSayer($("mc-say"));
  const take = async (file) => {
    if (await mcPicked(file, say, $("mc-say").parentElement)) mcFinishStep();
    else $("mc-again").hidden = mcLastCheckedBytes == null;
  };
  $("mc-pick").onclick = () => $("mc-file").click();
  $("mc-file").onchange = () => {
    const f = $("mc-file").files[0];
    $("mc-file").value = "";
    if (f) take(f);
  };
  $("mc-again").onclick = async () => {
    if (mcLastCheckedBytes && (await mcSend(mcLastCheckedBytes, say, mcLastPhrase))) mcFinishStep();
  };
  m.addEventListener("dragover", (e) => e.preventDefault());
  m.addEventListener("drop", (e) => {
    e.preventDefault();
    const f = e.dataTransfer.files[0];
    if (f && !mcWhyLocked()) take(f);
  });
  mcLockShow();
}

async function mcGate() {
  let m;
  try {
    m = await mcAsk();
  } catch (e) {
    st(textForUser(e, MC_STATUS_NOT_READ), 1);
    return;
  }
  if (!m.needed) return;
  mcBuild();
  mcStepShowing = true;
  $("landing").hidden = true;
  $("settings").hidden = true;
  $("rv").style.display = "none";
  $("crumb").textContent = "scanner microcode";
  $("mc").hidden = false;
  const say = mcSayer($("mc-say"));
  const finished = new Promise((y) => (mcFinishStep = y));
  if (m.step) say(m.step.text, m.step.is_error);
  if (m.outcome === "wait") mcWaitEarlierUpload(say);
  await finished;
  mcFinishStep = () => {};
  mcStepShowing = false;
  $("mc").hidden = true;
}

async function mcWaitEarlierUpload(say) {
  const m = await mcSettled();
  if (m.outcome === "runs") return mcFinishStep();
  say(m.failed_pick, true);
}

function mcSettingsBuild() {
  const host = $("settings") && $("settings").querySelector("section");
  if (!host || $("mc-set")) return;
  const d = document.createElement("div");
  d.id = "mc-set";
  d.innerHTML =
    '<div class="row"><b>Scanner microcode:</b><span id="mc-ver" class="note">…</span>' +
    '<button id="mc-replace">Replace</button><button id="mc-send">Send to scanner</button>' +
    '<input type="file" id="mc-refile" hidden></div><p class="note mc-why"></p><p class="note" id="mc-send-why"></p>' +
    '<p id="mc-rsay" class="note"></p>';
  host.append(d);
  const say = mcSayer($("mc-rsay"));
  $("mc-replace").onclick = () => $("mc-refile").click();
  $("mc-send").onclick = () => mcSendStored(say);
  $("mc-refile").onchange = async () => {
    const f = $("mc-refile").files[0];
    $("mc-refile").value = "";
    if (f) await mcPicked(f, say, $("mc-rsay").parentElement);
  };
  mcLockShow();
}
function mcSettingsShow() {
  const v = $("mc-ver");
  if (!v || !mcLastStatusOrNull) return;
  v.textContent = mcLastStatusOrNull.version;
  $("mc-replace").textContent = mcLastStatusOrNull.replace;
}

mcSettingsBuild();
const mcAskWhereShown = () => {
  if (mcStepShowing || location.hash === "#settings") mcAsk().catch((e) => st(textForUser(e, MC_STATUS_NOT_READ), 1));
};
addEventListener("hashchange", mcAskWhereShown);
addEventListener("scanner:changed", (e) => e.detail === "microcode" && mcAskWhereShown());
addEventListener(SANCHO_STREAM_OPENED_ASK_AGAIN, mcAskWhereShown);
addEventListener(SANCHO_STATE_HANDLED, mcLockShow);
