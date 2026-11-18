// SPDX-License-Identifier: GPL-2.0-or-later
// The page's output destinations (output spec 5, 8 and 11; plan
// 2026-11-15-output-destinations): the two output rows (only the
// selected scan type's row shows), the one writer of #scan.disabled,
// the session's destination and Setup's list of named WebDAV
// connections. index.html loads this deferred; review.js keeps the
// share writer and archive.js the archive mode. Wire
// (sancho/server/target.c):
//   GET  /api/connections            controller only; text, one record each
//   PUT  /api/connections/{id}       name=, url=, user=[, password=];
//                                    ?create=1 makes a new id
//   POST /api/connections/{id}/test  {"ok":true,"resume":...}
//                                    | {"ok":false,"error":...}
//   DELETE /api/connections/{id}     {"ok":true}
//   POST /api/connections/{id}/upload?name=&offset=[&size=][&exact=1]
//                                    a quick-scan segment (review.js's
//                                    connWrite, and the live JPEG's
//                                    connSink: size= on the last
//                                    segment only): {"name","offset"}
//                                    resume=tus: size= on every one,
//                                    [&upload=] the URL the first
//                                    answer added ({"upload"})
// Errors are {"error":"..."} (http_error), so api()'s e.message is the
// server's reason; the list GET is a text body, read with fetch so its
// status (401/403) reaches the not-controller state.
"use strict";

// ---------------------------------------------------------------- rows
let conns = [], connsErr = "", connsOk = false;
// the last pick's failure (a cancel), kept over a re-render until a choice
let quickSaid = "";
// sessionStorage, ss() from index.html: oq "folder" | "c:<id>" (a
// connection, decision 16), oa a connection id
const OUT_Q = "oq", OUT_A = "oa";
function parseConns(text) {
  const list = [];
  for (const block of text.split("\n\n")) {
    const c = {};
    for (const line of block.split("\n")) {
      const at = line.indexOf("=");
      if (at > 0) c[line.slice(0, at)] = line.slice(at + 1);
    }
    if (c.conn) { c.id = c.conn; list.push(c); }   // wire key: conn=<id>
  }
  return list;
}
async function connsRead() {
  const r = await fetch("/api/connections", { headers: H() });
  const text = await r.text();
  if (!r.ok) {
    let said = text;
    try { said = JSON.parse(text).error || text; } catch (e) {}
    const err = new Error(said);
    err.status = r.status;                 // panelLoad keeps 401/403 apart
    throw err;
  }
  return parseConns(text);
}
const connSel = () => conns.find((c) => c.id === (ss(OUT_A) || "")) || null;
const quickConnId = () => /^c:/.test(ss(OUT_Q) || "") ? ss(OUT_Q).slice(2) : "";
// the quick row's connection (review.js writes through it), or null
const quickConn = () => conns.find((c) => c.id === quickConnId()) || null;
const connOk = (c) => !!c && c.url !== "" && c.resume !== "untested";
function isArchiveMode() {
  return typeof arcOn !== "undefined" && arcOn;
}
// quick scan writes each JPEG while the scan runs (decision 17): a
// connection needs partial PUT; without the folder API (iOS, Firefox)
// only a connection writes
const quickConnFits = (c) => connOk(c) && c.resume !== "none";
function outReady() {
  if (isArchiveMode()) return connOk(connSel());
  if (quickConnId()) return quickConnFits(quickConn());
  return typeof showDirectoryPicker === "function" && ss(OUT_Q) === "folder";
}
// the only writer of #scan.disabled (output spec 9, plan Decision 12); it
// shows the selected mode's row, so a mode change re-gates and re-shows
function outGate() {
  const b = document.getElementById("scan");
  if (!b) return;
  const arch = isArchiveMode();
  const q = document.getElementById("oq-row"), a = document.getElementById("oa-row");
  if (q) q.hidden = arch;
  if (a) a.hidden = !arch;
  b.disabled = (arch && !arcFilm) || !outReady();
}
// a session change (claim, takeover, detach/attach): re-read and re-gate
function outSession() {
  if (typeof panelLoad === "function") panelLoad();
  else outRefresh();
}
// a select of the connections (value: the id), want chosen; a viewer
// sees no values
function connOptions(sel, want, first) {
  sel.innerHTML = "";
  if (typeof ctl !== "function" || !ctl()) {
    sel.append(new Option("this device is a viewer", ""));
    return;
  }
  sel.append(new Option(conns.length ? first : "no connections", ""));
  for (const x of conns) sel.append(new Option(x.name, x.id));
  sel.value = conns.some((x) => x.id === want) ? want : "";
}
const connSay = (c) => c.resume === "untested" ? "not tested: Test it in Setup"
  : c.name + " · " + c.url + " · " + c.resume;
async function outQuickShow() {
  const say = document.getElementById("oq-say"),
    btn = document.getElementById("oq-choose");
  if (!say) return;
  // a chosen connection that is gone (read and not there) is cleared
  if (quickConnId() && connsOk && !quickConn()) ss(OUT_Q, "");
  const id = quickConnId();
  const hasDir = typeof showDirectoryPicker === "function";
  connOptions(document.getElementById("oq-conn"), id,
              hasDir ? "or a connection…" : "choose a connection…");
  say.classList.remove("err");
  if (id) {
    btn.hidden = !hasDir;
    const c = quickConn();
    const partial = !c || c.resume !== "none";
    say.classList.toggle("err", !partial);
    say.textContent = !c
      ? (typeof ctl === "function" && ctl() ? "connection: reading the list…"
        : "connection: on the scanner, this device is a viewer")
      : partial ? "connection: " + connSay(c)
      : "connection: " + c.name + ": this connection can't take partial uploads; choose another";
    return;
  }
  if (!hasDir) {
    // iOS and Firefox: no folder picker, a connection only
    btn.hidden = true;
    ss(OUT_Q, "");
    say.textContent = "choose a connection (this browser has no folder write API)";
    return;
  }
  btn.hidden = false;
  btn.textContent = "Choose…";
  const name = ss(OUT_Q) === "folder" ? await outputFolderName() : "";
  say.textContent = ss(OUT_Q) === "folder"
    ? (name ? "folder: " + name : "folder: choose it again in Output")
    : quickSaid || "no folder chosen";   // a missing handle stays chosen: the write says so
  say.classList.toggle("err", ss(OUT_Q) !== "folder" && !!quickSaid &&
                              quickSaid !== "output folder: cancelled");
}
function outArchiveShow() {
  const sel = document.getElementById("oa-conn"),
    say = document.getElementById("oa-say");
  if (!sel) return;
  // a viewer: no values; the session choice is kept for a Take over
  connOptions(sel, ss(OUT_A) || "", "choose a connection…");
  if (typeof ctl !== "function" || !ctl()) {
    say.textContent = "connections are on the scanner: this device is a viewer";
    return;
  }
  const c = connSel();
  if (!c) ss(OUT_A, "");
  say.textContent = connsErr
    ? "connections: " + connsErr + " (Retry in Setup)"
    : !conns.length ? "no connections: add one in Setup"
    : !c ? "choose a connection"
    : connSay(c);
}
async function outRender() {
  await outQuickShow();
  outArchiveShow();
  outGate();
  const list = document.getElementById("tg-list");
  if (list && !list.hidden) renderConns();     // a viewer never renders rows
}
async function outRefresh() {
  try {
    if (typeof ctl === "function" && ctl()) {
      conns = await connsRead();
      connsErr = "";
      connsOk = true;
    }
  } catch (e) {
    // keep the last-known list; the row says why
    connsErr = String(e.message || e);
  }
  await outRender();
}
async function outQuickPick() {
  const say = document.getElementById("oq-say");
  try {
    if (typeof showDirectoryPicker !== "function")
      throw new Error("this browser has no folder write API: choose a connection");
    await chooseOutputFolder();
    ss(OUT_Q, "folder");
    quickSaid = "";
    say.classList.remove("err");
  } catch (e) {
    quickSaid = e.message;
    say.textContent = e.message;          // a cancel changes nothing
    say.classList.toggle("err", e.message !== "output folder: cancelled");
    return;
  }
  await outRefresh();
}
function outPanel() {
  const host = document.getElementById("output");
  if (!host || document.getElementById("outrows")) return false;
  const s = document.createElement("div");
  s.id = "outrows";
  s.innerHTML =
    '<div class="row" id="oq-row"><b>Quick scan output</b>' +
    '<span class="note" id="oq-say"></span>' +
    '<button id="oq-choose">Choose…</button>' +
    '<select id="oq-conn" aria-label="Quick scan connection"></select>' +
    '<a href="#settings">+ Add connection</a></div>' +
    '<div class="row" id="oa-row" hidden><label>Archive output' +
    '<select id="oa-conn" aria-label="Archive connection"></select></label>' +
    '<a href="#settings">+ Add connection</a>' +
    '<span class="note" id="oa-say"></span></div>';
  host.append(s);
  document.getElementById("oq-choose").onclick = outQuickPick;
  // "": back to the folder; else that connection
  document.getElementById("oq-conn").onchange = async () => {
    const id = document.getElementById("oq-conn").value;
    ss(OUT_Q, id ? "c:" + id : "");
    quickSaid = "";
    await outQuickShow();
    outGate();
  };
  document.getElementById("oa-conn").onchange = () => {
    ss(OUT_A, document.getElementById("oa-conn").value);
    outArchiveShow();
    outGate();
  };
  return true;
}

// -------------------------------------------------------------- Setup
let editing = null, connsAt = [];
function say(m, bad) {
  const p = document.getElementById("tg-say");
  if (!p) return;
  p.textContent = m;
  p.classList.toggle("err", !!bad);
}
function panel() {
  const host = document.getElementById("settings");
  if (!host) return false;
  const s = document.createElement("section");
  s.id = "tgt";
  s.innerHTML =
    '<h2><em>T</em>Network connections</h2>' +
    '<p class="note" id="tg-note">https: the scanner trusts the certificate in its ' +
    'pinned CA file (--ca-file), not the browser. Passwords are write-only: blank ' +
    'keeps the stored one.</p>' +
    '<p class="note" id="tg-state" hidden></p>' +
    '<div id="tg-list"></div>' +
    '<p class="note" id="tg-empty" hidden>No connections. Add one for archive output.</p>' +
    '<div id="tg-form">' +
    '<div class="row"><label>Name<input id="tg-name" maxlength="63"></label>' +
    '<label>URL<input id="tg-url" type="url" spellcheck="false" autocomplete="off" ' +
    'placeholder="https://nas.lan/dav/scans"></label></div>' +
    '<div class="row"><label>User<input id="tg-user" autocomplete="username"></label>' +
    '<label>Password<input id="tg-pass" type="password" ' +
    'autocomplete="new-password"></label></div>' +
    '<div class="row"><button id="tg-save">Save</button>' +
    '<button id="tg-add">Add another</button>' +
    '<button id="tg-clear" disabled>Clear password</button>' +
    '<button id="tg-retry" hidden>Retry</button></div></div>' +
    '<p id="tg-say" role="status" aria-live="polite"></p>';
  host.append(s);
  document.getElementById("tg-save").onclick = connSave;
  document.getElementById("tg-add").onclick = addConn;
  document.getElementById("tg-clear").onclick = connClear;
  document.getElementById("tg-retry").onclick = panelLoad;
  return true;
}
function panelState(kind, why) {
  const list = document.getElementById("tg-list");
  if (!list) return;
  const form = document.getElementById("tg-form"),
    empty = document.getElementById("tg-empty"),
    note = document.getElementById("tg-state"),
    retry = document.getElementById("tg-retry");
  list.hidden = kind === "viewer";     // an error keeps the last-known list
  empty.hidden = kind !== "ok" || connsAt.length > 0;
  form.hidden = kind === "viewer";
  note.hidden = kind === "ok";
  retry.hidden = kind !== "error";
  note.textContent = kind === "viewer"
    ? "Not the controller: the connections are shown on the device that controls " +
      "the scanner. Take over to see or edit them."
    : kind === "error" ? "connections: " + why : "";
}
function renderConns() {
  const list = document.getElementById("tg-list");
  if (!list) return;
  list.innerHTML = "";
  for (const c of connsAt) {
    const row = document.createElement("div");
    row.className = "row";
    const b = document.createElement("b");
    b.textContent = c.name;
    const u = document.createElement("span");
    u.className = "note";
    u.textContent = c.url + " · " +
      (c.resume === "untested" ? "not tested" : "tested: " + c.resume);
    const mk = (act, text) => {
      const btn = document.createElement("button");
      btn.textContent = text;
      btn.dataset.act = act;
      btn.dataset.id = c.id;
      btn.onclick = () => act === "edit" ? editConn(c)
        : act === "test" ? connTest(c.id) : connDelete(c.id);
      return btn;
    };
    row.append(b, u, mk("edit", "Edit"), mk("test", "Test"), mk("delete", "Delete"));
    list.append(row);
  }
  const empty = document.getElementById("tg-empty");
  if (empty) empty.hidden = connsAt.length > 0;
  const clear = document.getElementById("tg-clear");
  if (clear) {
    const ed = connsAt.find((x) => x.id === editing);
    clear.disabled = !ed || ed.password !== "set";
  }
}
function editConn(c) {
  editing = c.id;
  document.getElementById("tg-name").value = c.name;
  document.getElementById("tg-url").value = c.url;
  document.getElementById("tg-user").value = c.user;
  const pass = document.getElementById("tg-pass");
  pass.value = "";
  pass.placeholder = c.password === "set" ? "set: blank keeps it" : "not set";
  document.getElementById("tg-clear").disabled = c.password !== "set";
  say("");
}
function addConn() {
  editing = null;
  document.getElementById("tg-name").value = "";
  document.getElementById("tg-url").value = "";
  document.getElementById("tg-user").value = "";
  const pass = document.getElementById("tg-pass");
  pass.value = "";
  pass.placeholder = "not set";
  document.getElementById("tg-clear").disabled = true;
  say("");
}
function connId(name) {
  let base = "";
  try {
    base = name.normalize("NFKD").toLowerCase()
      .replace(/[^a-z0-9]+/g, "-").replace(/^-+|-+$/g, "").slice(0, 31);
  } catch (e) {
    base = name.toLowerCase().replace(/[^a-z0-9]+/g, "-")
      .replace(/^-+|-+$/g, "").slice(0, 31);
  }
  if (!base) base = "conn";
  let id = base, n = 1;
  while (connsAt.some((c) => c.id === id) && n < 100) {
    n++;
    const suffix = "-" + n;
    id = base.slice(0, 31 - suffix.length) + suffix;
  }
  return id;
}
function connBody() {
  const name = document.getElementById("tg-name").value.trim(),
    url = document.getElementById("tg-url").value.trim(),
    user = document.getElementById("tg-user").value.trim(),
    pass = document.getElementById("tg-pass").value;
  return "name=" + name + "\n" + "url=" + url + "\n" + "user=" + user + "\n" +
    // a blank password line keeps the stored one; Clear sends an empty one
    (pass !== "" ? "password=" + pass + "\n" : "");
}
async function connCreate(body) {
  let id = connId(document.getElementById("tg-name").value.trim());
  for (let i = 1; ; i++) {
    try {
      await api("/api/connections/" + encodeURIComponent(id) + "?create=1",
                { method: "PUT", body });
      return id;
    } catch (e) {
      if (i >= 3 || !/^id: exists/.test(String(e.message || e))) throw e;
      const suffix = "-" + (i + 1);
      id = id.slice(0, 31 - suffix.length) + suffix;
    }
  }
}
async function connReload() {
  connsAt = await connsRead();
  conns = connsAt;                 // one read for both surfaces
  connsErr = "";
  connsOk = true;
  panelState("ok");
  renderConns();
  await outRender();
}
async function connSave() {
  try {
    let id = editing;
    if (id) {
      await api("/api/connections/" + encodeURIComponent(id),
                { method: "PUT", body: connBody() });
    } else {
      id = await connCreate(connBody());
    }
    editing = id;
    ss(OUT_A, id);                 // a new connection is this session's choice
    document.getElementById("tg-pass").value = "";
    await connReload();
    const c = connsAt.find((x) => x.id === id);
    if (c) editConn(c);            // keeps the form on the saved connection
    say("saved: " + (c ? c.name : id));
  } catch (e) { say(e.message, 1); }
}
async function connTest(id) {
  try {
    const j = await api("/api/connections/" + encodeURIComponent(id) + "/test",
                        { method: "POST" });
    if (!j.ok) throw new Error(j.error);
    const c = connsAt.find((x) => x.id === id);
    let said = "tested: " + j.resume;
    if (c && /^https:/.test(c.url)) said += " (certificate accepted)";
    await connReload();
    say(said);
  } catch (e) {
    let said = String(e.message || e);
    // sc_webdav's probe says "target: TLS: ..." for a certificate it
    // cannot verify against --ca-file
    if (/^target: TLS:/.test(said))
      said += " — put the NAS certificate in the scanner's pinned CA file (--ca-file)";
    try { await connReload(); } catch (e2) {}
    say(said, 1);
  }
}
async function connDelete(id) {
  const c = connsAt.find((x) => x.id === id);
  if (!confirm("Delete connection " + (c ? c.name : id) + "?")) return;
  try {
    await api("/api/connections/" + encodeURIComponent(id), { method: "DELETE" });
    if (editing === id) addConn();
    if (ss(OUT_A) === id) ss(OUT_A, "");
    await connReload();
    say("connection deleted");
  } catch (e) { say(e.message, 1); }
}
async function connClear() {
  if (!editing) return;
  try {
    await api("/api/connections/" + encodeURIComponent(editing),
              { method: "PUT", body: "password=\n" });
    document.getElementById("tg-pass").value = "";
    await connReload();
    say("password cleared");
  } catch (e) { say(e.message, 1); }
}
async function panelLoad() {
  // the claim is async (index.html's boot): wait for it, then read. A
  // refused read never blanks the list; the last-known one stays.
  for (let i = 0; i < 40 && !(typeof ctl === "function" && ctl()); i++)
    await new Promise((r) => setTimeout(r, 100));
  if (!(typeof ctl === "function" && ctl())) panelState("viewer");
  else {
    try {
      connsAt = await connsRead();
      conns = connsAt;                 // one read for both surfaces
      connsErr = "";
      connsOk = true;
      panelState("ok");
      // a re-read (claim, #settings) must not clobber an action's message
      if (!document.getElementById("tg-say").textContent)
        say("connections: " + connsAt.length);
    } catch (e) {
      if (e.status === 401 || e.status === 403) panelState("viewer");
      else panelState("error", e.message);
    }
  }
  await outRender();                   // row, SCAN and note on every path
}

// --------------------------------------------------------------- boot
panel();
outPanel();
addEventListener("hashchange", () => {
  if (location.hash === "#settings" && typeof panelLoad === "function")
    panelLoad();
});
panelLoad();
