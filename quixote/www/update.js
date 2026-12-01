// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let updLastAnswerOrNull = null;
let updEngineViewOrNull = null;
let updVersionAtLoad = "",
  updNewerVersionRunning = "";
let updLastClickFailure = "";

function updTaskUnderWay() {
  return (
    typeof lastQ === "object" &&
    lastQ.tasks.some((x) => /^(queued|running|waiting)$/.test(x.state))
  );
}
const updScanOpen = () => location.hash.startsWith("#s=");
function updWhyInstallBlocked() {
  const why = updEngineViewOrNull.why;
  if (!ctl()) return why.away;
  if (why.busy !== why.idle && updTaskUnderWay()) return why.busy;
  return why.idle;
}
async function updLook() {
  const answerAsked = updLastAnswerOrNull,
    versionAsked = updNewerVersionRunning;
  const view = answerAsked ? await ft("updateView", JSON.stringify(answerAsked), String(versionAsked)) : null;
  const nothingNewerMeanwhile = answerAsked === updLastAnswerOrNull && versionAsked === updNewerVersionRunning;
  if (nothingNewerMeanwhile) updEngineViewOrNull = view;
}
function updPanelBuildOnce() {
  const s = $("upd");
  if (!s || $("upi")) return;
  s.innerHTML =
    "<h2><em>U</em>Scanner update</h2>" +
    '<div class="row"><b>Running</b><span id="upcur"></span></div>' +
    '<label>Channel <select id="upch" aria-label="Update channel">' +
    '<option value="release">release: tagged versions</option>' +
    '<option value="main">main: every green build</option></select></label>' +
    '<div class="row"><b id="upv"></b><span id="upsz" class="note"></span></div>' +
    '<ul id="upcl" class="note"></ul>' +
    '<progress id="upp" max="1" value="0" hidden' +
    ' style="width:100%;height:16px;accent-color:var(--blue)"></progress>' +
    '<div class="row"><button id="upi">Install</button>' +
    '<button id="upk">Check now</button>' +
    '<span id="upwhy" class="note"></span></div>' +
    '<div id="upst" class="err"></div>';
  $("upi").onclick = updInstall;
  $("upk").onclick = () => updChannel(updLastAnswerOrNull.channel);
  $("upch").onchange = () => updChannel($("upch").value);
}
function updRender() {
  const v = updLastAnswerOrNull && updEngineViewOrNull,
    n = $("upn");
  if (!v) {
    n.hidden = true;
    $("upd").hidden = true;
    return;
  }
  updPanelBuildOnce();
  $("upd").hidden = false;
  n.textContent = v.notice;
  n.hidden = !n.textContent;
  $("upcur").textContent = v.running;
  const userIsPickingChannel = document.activeElement === $("upch");
  if (!userIsPickingChannel) $("upch").value = v.channel;
  $("upv").textContent = v.state;
  $("upsz").textContent = v.size;
  const cl = $("upcl");
  cl.textContent = "";
  for (const line of v.changelog) {
    const li = document.createElement("li");
    li.textContent = line;
    cl.append(li);
  }
  const p = $("upp");
  p.hidden = !v.moving;
  if (v.moving) {
    p.max = v.max;
    p.value = v.value;
  }
  const why = updWhyInstallBlocked();
  $("upi").disabled = !!why || !v.can_install;
  $("upi").textContent = v.install;
  $("upk").disabled = !ctl() || !v.settled;
  $("upch").disabled = !ctl() || !v.settled;
  $("upwhy").textContent = why;
  $("upst").textContent = updLastClickFailure;
}
async function updFetchHasOwnUpdate() {
  try {
    const r = await fetch("/api/update");
    if (r.status === 404) {
      updLastAnswerOrNull = null;
      return false;
    }
    if (r.ok) updLastAnswerOrNull = await r.json();
  } catch (sanchoRestarting) {
    return true;
  }
  return true;
}
async function updVersion() {
  try {
    const v = (await api("/api/status")).version;
    if (!updVersionAtLoad) updVersionAtLoad = v;
    else if (v !== updVersionAtLoad) updNewerVersionRunning = v;
  } catch (sanchoRestarting) {
    return updReload();
  }
  updReload();
}
function updReload() {
  if (updNewerVersionRunning && !updScanOpen()) location.reload();
}
async function updSend(path, body) {
  updLastClickFailure = "";
  try {
    const o = { method: "POST" };
    if (body !== undefined) {
      o.headers = { "Content-Type": "application/json" };
      o.body = JSON.stringify(body);
    }
    updLastAnswerOrNull = await api(path, o);
  } catch (e) {
    updLastClickFailure = e.message;
    await updFetchHasOwnUpdate();
  }
  await updLook();
  updRender();
}
function updInstall() {
  if (!updEngineViewOrNull || updWhyInstallBlocked()) return;
  updSend("/api/update/install");
}
function updChannel(channel) {
  updSend("/api/update/channel", { channel });
}
async function updAskScanner() {
  if (!(await updFetchHasOwnUpdate())) {
    updEngineViewOrNull = null;
    return updRender();
  }
  await updVersion();
  await updLook();
  updRender();
}
let updAskingNow = null,
  updAskAgainAfter = false;
function updFollow() {
  if (updAskingNow) {
    updAskAgainAfter = true;
    return updAskingNow;
  }
  updAskingNow = (async () => {
    do {
      updAskAgainAfter = false;
      await updAskScanner();
    } while (updAskAgainAfter);
    updAskingNow = null;
  })();
  return updAskingNow;
}
addEventListener("hashchange", updReload);
addEventListener("scanner:open", updFollow);
addEventListener("scanner:changed", (e) => e.detail === "update" && updFollow());
const updRedraw = () => updLastAnswerOrNull && !$("settings").hidden && updRender();
addEventListener("scanner:state", updRedraw);
addEventListener("hashchange", updRedraw);
updFollow();
