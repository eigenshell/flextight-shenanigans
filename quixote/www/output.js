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
  const full = !c.path_none && lib.path;
  path.textContent = full || c.path;
  path.title = full ? "the full path, as library.json says it" : PATH_NAME_ONLY;
  path.classList.toggle("none", c.path_none);
  const set = document.getElementById("oq-setpath");
  set.hidden = !libWritable();
  set.textContent = lib.path ? "Change full path\u2026" : "Set full path\u2026";
  document.getElementById("oq-pathform").hidden ||= !libWritable();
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
const PATH_NAME_ONLY = "the browser tells a page the folder's name only, never where it is: set the full path to show it here";
function outPathForm(open) {
  const form = document.getElementById("oq-pathform"),
    input = document.getElementById("oq-fullpath");
  form.hidden = !open;
  if (open) {
    input.value = lib.path;
    input.focus();
  }
}
function outPanel() {
  const host = document.getElementById("output");
  if (!host || document.getElementById("outrows")) return;
  const s = document.createElement("div");
  s.id = "outrows";
  s.innerHTML =
    '<div class="row"><div id="oq-path"></div>' +
    '<span id="oq-ok" class="okp" role="img" aria-label="library open" hidden>\u2705</span></div>' +
    '<p class="note" id="oq-say"></p>' +
    '<div class="row"><button id="oq-allow" hidden>Allow access</button>' +
    '<button id="oq-choose">Choose\u2026</button>' +
    '<button id="oq-create" hidden>Create library here</button>' +
    '<button id="oq-setpath" hidden>Set full path\u2026</button></div>' +
    '<form class="row" id="oq-pathform" hidden><input id="oq-fullpath" aria-label="full path of the library folder" ' +
    'placeholder="/srv/scans" spellcheck="false" autocomplete="off">' +
    '<button id="oq-savepath">Save</button><button type="button" id="oq-cancelpath">Cancel</button></form>';
  host.append(s);
  document.getElementById("oq-choose").onclick = () => outClick(libPick);
  document.getElementById("oq-create").onclick = () => outClick(libCreateOnClick);
  document.getElementById("oq-allow").onclick = () => outClick(() => libPermission(true));
  document.getElementById("oq-setpath").onclick = () => outPathForm(true);
  document.getElementById("oq-cancelpath").onclick = () => outPathForm(false);
  document.getElementById("oq-pathform").onsubmit = (e) => {
    e.preventDefault();
    const path = document.getElementById("oq-fullpath").value.trim();
    outPathForm(false);
    outClick(() => libSetPath(path));
  };
}

outPanel();
libBooted.then(() => {
  outEnableScanWhenReady();
  return outShow();
});
