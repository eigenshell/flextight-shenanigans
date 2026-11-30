// SPDX-License-Identifier: GPL-2.0-or-later
// The microcode step (notes/specs/2026-11-24-sancho-setup-design.md,
// Part C). After a power-up the scanner runs its boot loader and needs
// MICROCOD.3XX before anything else. Sancho ships none: the user hands
// it the file from their own FlexColor install, once; Sancho keeps it
// and uploads it by itself at every power-up after.
//
// On load (index.html: mcGate() before the first route) the page asks
// Sancho (GET /setup/microcode). The loader answering with nothing to
// give it (none stored, or the stored one's upload failed), or an upload
// on its way: this step, before any scanner screen (route() asks
// mcHold()). The file is checked here first (ftweb.wasm: libft's known
// list, exactly 65536 bytes and a tested sha256); anything else is
// refused with its size and sha256 named and a request to report it. No
// "upload anyway": a wrong image drives the drum. Then POST, and the
// page waits for the microcode to answer before it goes on: it asks
// again at each change Sancho says on its event stream ("changed"
// microcode, review_queue.js's sancho:changed), never by time.
//
// Settings: "Scanner microcode: <version>" and Replace (the same check
// and POST; with the microcode already running, Sancho only stores it).
// index.html loads this deferred and shares its globals ($, H, ft, st).
"use strict";

// TODO(lead): Hasselblad's FlexColor download page. No URL could be
// verified (2026-11-26: hasselblad.com's downloads list no FlexColor);
// while this is empty the step names the download without a link.
const MC_DOWNLOAD_URL = "";
// the only size a MICROCOD.3XX has
const MC_BYTES = 65536;

// Sancho's last answer (GET /setup/microcode); null before the first
let mcLast = null;
// the step is showing: route() shows nothing else
let mcIsUp = false;
// the step is done (the microcode answers): mcGate goes on
let mcDone = () => {};
// the last file that passed the check: Try again sends it once more
let mcBytes = null;

function mcHold() {
  return mcIsUp;
}

// a function that says text in el, as an error when is_error
function mcSayer(el) {
  return (text, is_error) => {
    el.textContent = text;
    el.classList.toggle("err", !!is_error);
    el.classList.toggle("note", !is_error);
  };
}

// Sancho's state now (and the settings row redrawn)
async function mcAsk() {
  const r = await fetch("/setup/microcode", { headers: H() });
  if (!r.ok) throw new Error("scanner microcode: Sancho said " + r.status);
  mcLast = await r.json();
  mcSettingsShow();
  return mcLast;
}

// Sancho's next word on the microcode: a promise kept at its event
// stream's next change of it, or at the stream's (re)opening (what
// changed meanwhile unknown). Taken before the question it follows: no
// change falls between
function mcNext() {
  return new Promise((y) => {
    const on = (e) => {
      if (e.type === "sancho:changed" && e.detail !== "microcode") return;
      removeEventListener("sancho:changed", on);
      removeEventListener("sancho:open", on);
      y();
    };
    addEventListener("sancho:changed", on);
    addEventListener("sancho:open", on);
  });
}

// Sancho's state once no upload runs: asked now, and again at each of
// its changes. A question that fails is asked at the next one (said
// with say, when given)
async function mcSettled(say) {
  for (;;) {
    const next = mcNext();
    try {
      const m = await mcAsk();
      if (m.state !== "uploading") return m;
    } catch (e) {
      if (say) say(e.message + "; asking again once Sancho says more…", true);
    }
    await next;
  }
}

// the step is needed: an upload runs, or the loader answers and Sancho
// has nothing that worked to give it
function mcIsNeeded(m) {
  return m.state === "uploading" ||
    (m.scanner === "loader" && (m.stored === null || m.state === "failed"));
}

// why Sancho refused the POST, in words
function mcRefusal(status, j) {
  switch (status) {
    case 400:
      return "Sancho refused it: " + j.size + " bytes, not " + MC_BYTES + ". Please report it.";
    case 422:
      return "Sancho refused it: sha256 " + j.sha256 + " is not on its known list. Please report it.";
    case 401:
    case 403:
      return "another device controls the scanner: Take over first";
    case 409:
      return "the scanner is busy (" + (j.error || "a scan") + "): try again when it is done";
    default:
      return "Sancho: " + status + (j.error ? " " + j.error : "");
  }
}

// Sends the checked bytes; with an upload asked, waits until it ended.
// true: stored (and, when uploaded, the microcode answers)
async function mcSend(bytes, say) {
  say("sending it to Sancho…");
  let r, j;
  try {
    r = await fetch("/setup/microcode", {
      method: "POST",
      headers: H({ "Content-Type": "application/octet-stream" }),
      body: bytes,
    });
    j = await r.json().catch(() => ({}));
  } catch (e) {
    say("Sancho: " + e.message, true);
    return false;
  }
  if (r.status !== 202) {
    say(mcRefusal(r.status, j), true);
    return false;
  }
  mcBytes = bytes;
  if (!j.uploading) {
    await mcAsk().catch(() => {});
    say("stored: " + j.stored.version);
    return true;
  }
  say("uploading the microcode to the scanner (up to a minute)…");
  const m = await mcSettled(say);
  if (m.scanner === "microcode") {
    say("the microcode runs: " + j.stored.version);
    return true;
  }
  say("the upload failed: " + (m.error || "the scanner did not start its microcode") +
      ". The file is stored: Try again sends it once more.", true);
  return false;
}

// A file the user picked or dropped: checked here, then sent. Refused:
// its size and sha256 named, nothing sent. true when it went up.
async function mcPicked(file, say) {
  let bytes, c;
  try {
    bytes = new Uint8Array(await file.arrayBuffer());
    c = await ft("microcodeCheck", bytes);
  } catch (e) {
    say(file.name + ": " + e.message, true);
    return false;
  }
  switch (c.result) {
    case "ok":
      return mcSend(bytes, say);
    case "size":
      say(file.name + " is " + c.size + " bytes, not " + MC_BYTES + " (sha256 " + c.sha256 +
          "): not the scanner's microcode. Pick MICROCOD.3XX; if this is the file from your " +
          "FlexColor install, please report its size and sha256.", true);
      return false;
    default:
      say(file.name + " is not a microcode this page knows (sha256 " + c.sha256 + "): not sent, " +
          "an untested microcode could drive the scanner wrong. Please report the sha256 with " +
          "your FlexColor version and scanner model.", true);
      return false;
  }
}

// ------------------------------------------------------------ the step
function mcBuild() {
  if ($("mc")) return;
  const m = document.createElement("main");
  m.id = "mc";
  m.hidden = true;
  m.innerHTML =
    '<section><h2><em>M</em>Scanner microcode</h2>' +
    "<p>The scanner waits for its microcode, as after every power-up. Sancho keeps a copy " +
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
    '<input type="file" id="mc-file" hidden></div>' +
    '<p id="mc-say" class="note"></p></section>';
  $("landing").before(m);
  const get = $("mc-get");
  get.textContent = "No FlexColor? Hasselblad gives it away free; every FlexColor from " +
    "3.6.6 to 4.8.13 carries the same MICROCOD.3XX.";
  if (MC_DOWNLOAD_URL) {
    const a = document.createElement("a");
    a.href = MC_DOWNLOAD_URL;
    a.rel = "noopener";
    a.target = "_blank";
    a.textContent = "FlexColor download";
    get.append(" ", a);
  }
  const say = mcSayer($("mc-say"));
  const take = async (file) => {
    if (await mcPicked(file, say)) mcDone();
    else $("mc-again").hidden = mcBytes == null;
  };
  $("mc-pick").onclick = () => $("mc-file").click();
  $("mc-file").onchange = () => {
    const f = $("mc-file").files[0];
    $("mc-file").value = "";
    if (f) take(f);
  };
  $("mc-again").onclick = async () => {
    if (mcBytes && (await mcSend(mcBytes, say))) mcDone();
  };
  // a file dropped anywhere on the step (macOS: out of FlexColor.app)
  m.addEventListener("dragover", (e) => e.preventDefault());
  m.addEventListener("drop", (e) => {
    e.preventDefault();
    const f = e.dataTransfer.files[0];
    if (f) take(f);
  });
}

// Shows the step when Sancho needs the file, and returns once the
// microcode answers (at once when it is not needed, or Sancho cannot
// be asked: said).
async function mcGate() {
  let m;
  try {
    m = await mcAsk();
  } catch (e) {
    st(e.message, 1);
    return;
  }
  if (!mcIsNeeded(m)) return;
  mcBuild();
  mcIsUp = true;
  $("landing").hidden = true;
  $("settings").hidden = true;
  $("rv").style.display = "none";
  $("crumb").textContent = "scanner microcode";
  $("mc").hidden = false;
  const say = mcSayer($("mc-say"));
  const finished = new Promise((y) => (mcDone = y));
  if (m.state === "uploading") {
    say("uploading the microcode to the scanner…");
    mcWaitUpload(say);
  } else if (m.state === "failed") {
    say("the last upload failed: " + m.error + ". Pick the file again to retry.", true);
  }
  await finished;
  mcDone = () => {};
  mcIsUp = false;
  $("mc").hidden = true;
}

// an upload Sancho had started before this page came: wait for its end
async function mcWaitUpload(say) {
  const m = await mcSettled();
  if (m.scanner === "microcode") return mcDone();
  say("the upload failed: " + (m.error || "the scanner did not start its microcode") +
      ". Pick the file again to retry.", true);
}

// ------------------------------------------------------------ settings
function mcSettingsBuild() {
  const host = $("settings") && $("settings").querySelector("section");
  if (!host || $("mc-set")) return;
  const d = document.createElement("div");
  d.id = "mc-set";
  d.innerHTML =
    '<div class="row"><b>Scanner microcode:</b><span id="mc-ver" class="note">…</span>' +
    '<button id="mc-replace">Replace</button><input type="file" id="mc-refile" hidden></div>' +
    '<p id="mc-rsay" class="note"></p>';
  host.append(d);
  const say = mcSayer($("mc-rsay"));
  $("mc-replace").onclick = () => $("mc-refile").click();
  $("mc-refile").onchange = async () => {
    const f = $("mc-refile").files[0];
    $("mc-refile").value = "";
    if (f) await mcPicked(f, say);
  };
}
function mcSettingsShow() {
  const v = $("mc-ver");
  if (!v || !mcLast) return;
  v.textContent = mcLast.stored ? mcLast.stored.version : "none stored";
  $("mc-replace").textContent = mcLast.stored ? "Replace" : "Choose…";
}

mcSettingsBuild();
// the settings row as Sancho has it now, each time Settings opens and
// at each change Sancho says while it is open
const mcSettingsAsk = () => {
  if (location.hash === "#settings") mcAsk().catch((e) => st(e.message, 1));
};
addEventListener("hashchange", mcSettingsAsk);
addEventListener("sancho:changed", (e) => e.detail === "microcode" && !mcIsUp && mcSettingsAsk());
