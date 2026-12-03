// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let lastClickOutcomeSaid = "",
  lastClickFailed = false;
function outReady() {
  return typeof showDirectoryPicker === "function" && libWritable();
}
function outEnableScanWhenReady() {
  const b = document.getElementById("scan");
  if (b) b.disabled = !outReady();
}
function outWords() {
  return ft("libraryWords", { api: typeof showDirectoryPicker === "function",
                              dir: lib.dir ? lib.dir.name : null, perm: lib.permission, state: lib.state,
                              why: lib.why, said: lastClickOutcomeSaid, said_bad: lastClickFailed });
}
async function outShow() {
  if (!document.getElementById("oq-say")) return;
  const c = (await outWords()).card,
    say = document.getElementById("oq-say"),
    path = document.getElementById("oq-path"),
    pathOk = document.getElementById("oq-ok"),
    pick = document.getElementById("oq-choose");
  pick.hidden = c.pick_hidden;
  pick.textContent = c.pick_label;
  document.getElementById("oq-create").hidden = c.make_hidden;
  document.getElementById("oq-allow").hidden = c.allow_hidden;
  path.textContent = c.path;
  path.classList.toggle("none", c.path_none);
  pathOk.hidden = !c.path_ok;
  say.textContent = c.text;
  say.hidden = c.path_ok && !c.bad && !lastClickOutcomeSaid;
  say.classList.toggle("err", c.bad);
}
async function outRefresh() {
  await libBooted;
  await libRefresh();
}
function outSession() {
  outRefresh();
}
async function outClick(buttonAction) {
  lastClickOutcomeSaid = "";
  lastClickFailed = false;
  try {
    await buttonAction();
  } catch (e) {
    const cancel = e.message === "cancelled";
    lastClickOutcomeSaid = cancel ? "choosing cancelled: nothing changed" : libErr(e);
    lastClickFailed = !cancel;
  }
  outEnableScanWhenReady();
  await outShow();
  if (typeof recentShow === "function") recentShow().catch(() => {});
}
function outPanel() {
  const host = document.getElementById("output");
  if (!host || document.getElementById("outrows")) return;
  const s = document.createElement("div");
  s.id = "outrows";
  s.innerHTML =
    '<div class="row"><div id="oq-path" title="the browser tells a page the folder\'s name only, never where it is"></div>' +
    '<span id="oq-ok" class="okp" role="img" aria-label="library open" hidden>\u2705</span></div>' +
    '<p class="note" id="oq-say"></p>' +
    '<div class="row"><button id="oq-allow" hidden>Allow access</button>' +
    '<button id="oq-choose">Choose\u2026</button>' +
    '<button id="oq-create" hidden>Create library here</button></div>';
  host.append(s);
  document.getElementById("oq-choose").onclick = () => outClick(libPick);
  document.getElementById("oq-create").onclick = () => outClick(libCreateOnClick);
  document.getElementById("oq-allow").onclick = () => outClick(() => libPermission(true));
}

outPanel();
libBooted.then(() => {
  outEnableScanWhenReady();
  return outShow();
});
