// SPDX-License-Identifier: GPL-2.0-or-later
// Sancho's own update (notes/specs/2026-11-23-sancho-pico-update-design.md,
// flow 2 and 6; the routes: sancho/server/update.h). The header says
// "update X available" on every screen; Settings shows the running
// version and build, the channel, the changelog and Install. An older
// build is only offered after the user switched channel (Sancho's rule):
// it reads "downgrade to X". Nothing installs by
// itself (D2): only Install starts it, and Install is refused while a task
// is queued, running or waiting (Sancho refuses it then too) or another
// device controls the scanner. Once /api/status names another version
// (Sancho restarted into it) the page reloads, unless a scan is open
// (its review screen): then as soon as it is closed. A Sancho without
// its own update (the Debian box: ft-update) answers /api/update 404, and
// none of this shows. Sancho is asked when it says something changed,
// never by time: its event stream's "changed" update (each step, the
// progress by whole percents) and the stream's (re)opening (a restart),
// review_queue.js's sancho:* events. index.html loads this deferred,
// after review.js (lastQ, the queue's last snapshot). What it shows is
// the engine's (qx_words, ft("updateView")): made once per answer from
// Sancho, read by every render.
"use strict";

// GET /api/update's last answer; null: none yet, or no own update
let updNow = null;
// the engine's view of updNow and updNew (updLook); null with updNow
let updView = null;
// the version this page was loaded with (/api/status), and a newer one
let updBoot = "",
  updNew = "";
// the last click's failure, shown until the next click
let updSaid = "";

// a task queued, running or waiting (review.js's last snapshot)
function updBusy() {
  return (
    typeof lastQ === "object" &&
    lastQ.tasks.some((x) => /^(queued|running|waiting)$/.test(x.state))
  );
}
// a scan open on this page: its review screen
const updScanOpen = () => location.hash.startsWith("#s=");
// why Install cannot be used now, beyond what the state line says; ""
// for nothing (the engine's words for this page's situation)
function updWhy() {
  const why = updView.why;
  if (!ctl()) return why.away;
  // the queue only asked where it matters (an offer, nothing under way)
  if (why.busy !== why.idle && updBusy()) return why.busy;
  return why.idle;
}
// updNow and updNew as the engine sees them, kept in updView; a newer
// answer or version meanwhile keeps its own (its own look follows it)
async function updLook() {
  const u = updNow,
    v = updNew;
  const view = u ? await ft("updateView", JSON.stringify(u), String(v)) : null;
  if (u === updNow && v === updNew) updView = view;
}
// the settings section, built once
function updPanel() {
  const s = $("upd");
  if (!s || $("upi")) return;
  s.innerHTML =
    "<h2><em>U</em>Sancho update</h2>" +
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
  $("upk").onclick = () => updChannel(updNow.channel);
  $("upch").onchange = () => updChannel($("upch").value);
}
// the header's notice and the settings section, as Sancho said last
function updRender() {
  const v = updNow && updView,
    n = $("upn");
  if (!v) {
    n.hidden = true;
    $("upd").hidden = true;
    return;
  }
  updPanel();
  $("upd").hidden = false;
  n.textContent = v.notice;
  n.hidden = !n.textContent;
  $("upcur").textContent = v.running;
  // a choice being sent stays as picked until Sancho answers
  if (document.activeElement !== $("upch")) $("upch").value = v.channel;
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
  const why = updWhy();
  $("upi").disabled = !!why || !v.can_install;
  $("upi").textContent = v.install;
  $("upk").disabled = !ctl() || !v.settled;
  $("upch").disabled = !ctl() || !v.settled;
  $("upwhy").textContent = why;
  $("upst").textContent = updSaid;
}
// GET /api/update; false when this Sancho has no own update (404)
async function updFetch() {
  try {
    const r = await fetch("/api/update");
    if (r.status === 404) {
      updNow = null;
      return false;
    }
    if (r.ok) updNow = await r.json();
  } catch (e) {
    // Sancho restarting: the last answer stays, asked again once its
    // event stream opens again
  }
  return true;
}
// another version running than this page was loaded with: reload, now
// or once the scan open here is closed
async function updVersion() {
  try {
    const v = (await api("/api/status")).version;
    if (!updBoot) updBoot = v;
    else if (v !== updBoot) updNew = v;
  } catch (e) {
    // Sancho restarting: asked again once its event stream opens again
  }
  updReload();
}
function updReload() {
  if (updNew && !updScanOpen()) location.reload();
}
// a click's answer (the status) shown, or its failure
async function updSend(path, body) {
  updSaid = "";
  try {
    const o = { method: "POST" };
    if (body !== undefined) {
      o.headers = { "Content-Type": "application/json" };
      o.body = JSON.stringify(body);
    }
    updNow = await api(path, o);
  } catch (e) {
    updSaid = e.message;
    await updFetch();
  }
  await updLook();
  updRender();
}
// Install: the user's click is the only start (no silent install)
function updInstall() {
  if (!updView || updWhy()) return;
  updSend("/api/update/install");
}
// a channel picked (the same one again: a new check); Sancho answers
// with its target version, installed only by Install
function updChannel(channel) {
  updSend("/api/update/channel", { channel });
}
// Sancho asked: its update, then its version (not when it has no own
// update), drawn
async function updTick() {
  if (!(await updFetch())) {
    updView = null;
    return updRender();
  }
  await updVersion();
  await updLook();
  updRender();
}
// updTick one at a time: asked while one is on its way, once more after
// it (a burst of changes: at most two questions, at Sancho's pace)
let updAsking = null,
  updAgain = false;
function updFollow() {
  if (updAsking) {
    updAgain = true;
    return updAsking;
  }
  updAsking = (async () => {
    do {
      updAgain = false;
      await updTick();
    } while (updAgain);
    updAsking = null;
  })();
  return updAsking;
}
addEventListener("hashchange", updReload);
addEventListener("sancho:open", updFollow);
addEventListener("sancho:changed", (e) => e.detail === "update" && updFollow());
// the section redrawn as the queue and the session change under it
// (Install's gate), and when Settings opens
const updRedraw = () => updNow && !$("settings").hidden && updRender();
addEventListener("sancho:state", updRedraw);
addEventListener("hashchange", updRedraw);
updFollow();
