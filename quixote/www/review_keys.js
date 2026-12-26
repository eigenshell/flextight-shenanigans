// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let KM = null;
ft("keymaps").then(
  (k) => (KM = k),
  (e) => st(plainAfterLog("keymaps", e, "keyboard shortcuts could not load: reload the page"), 1),
);
const preset = () => (KM && KM.keys[ls("keys")] ? ls("keys") : "qwerty");
const keyFor = (a) => (KM && KM.hint[preset()][a]) || "";
function act(a) {
  const m = a.match(/^([cmyd])([+-])$/);
  const step = m && ["cmyd".indexOf(m[1]), m[2] === "+" ? 1 : -1];
  if (reviewSlim() && (m || a === "reset")) {
    if (m) colourNotTaken(clicksWithOneMore(...step), colourStepSaid(...step));
    else colourNotTaken(clicksAfterReset());
    return;
  }
  if (m) return click(...step);
  ({
    prev: () => stepInStripOrder(-1),
    next: () => stepInStripOrder(1),
    first: () => pickAsAsked(frames[0]),
    last: () => pickAsAsked(frames[frames.length - 1]),
    confirm: () => decide("confirmed"),
    skip: () => decide("skipped"),
    undo: () => decide("pending"),
    reset,
    left: () => turn(-90),
    right: () => turn(90),
    name: () => $("name").focus(),
    zoom: toggleZoom,
    "split-here": splitFrame,
    "merge-next": mergeNext,
    "res+": () => resStep(1),
    "res-": () => resStep(-1),
    "probe-focus": () => frameSet(sel, ppiOf(sel), probeOf(sel) ? 0 : 1),
    invert: invToggle,
    "undo-edit": () => undoEdit(-1),
    "redo-edit": () => undoEdit(1),
    keys: keymap,
    esc: () => {
      if (!$("km").hidden) return keymap();
      if (cancelCountdown) cancelStart();
    },
  })[a]();
}
function keymap() {
  const k = $("km"),
    isShown = !k.hidden;
  actionTaken("keys.shown").done({ from: isShown, to: !isShown });
  if (isShown) k.hidden = true;
  else keymapShow();
}
function keymapShow() {
  const k = $("km"),
    p = preset(),
    rows = (KM ? KM.rows[p] : []).map(
      ([keys, what]) =>
        "<tr><td>" +
        keys.map((x) => "<kbd>" + x.replace(/</g, "&lt;") + "</kbd>").join(" ") +
        "</td><td>" +
        what +
        "</td></tr>",
    );
  k.innerHTML =
    '<div class="row"><b>Keys</b><select id="kp" aria-label="Keyboard layout">' +
    (KM ? KM.presets : [])
      .map(
        (x) => "<option" + (x === p ? " selected" : "") + ">" + x + "</option>",
      )
      .join("") +
    '</select><button id="kx">Close (Esc)</button></div><table>' +
    rows.join("") +
    "</table>";
  $("kp").onchange = () => {
    const from = preset();
    ls("keys", $("kp").value);
    actionTaken("keys.layout").done({ from, to: preset() });
    keymapShow();
    if (frame(sel)) keys(sel);
  };
  $("kx").onclick = keymap;
  k.hidden = false;
}
function onKey(e) {
  if (
    location.hash.slice(1, 3) !== "s=" ||
    $("dlg").open
  )
    return;
  const inField = /INPUT|SELECT|TEXTAREA/.test(e.target.tagName);
  if (e.ctrlKey && !e.metaKey && !e.altKey) {
    const t = (KM && KM.ctrl[preset()]) || {},
      ctrlShiftZReportedAsLowercase = e.shiftKey && e.key.toLowerCase() === "z",
      key = ctrlShiftZReportedAsLowercase ? "Z" : e.key,
      a = inField ? "" : t[key];
    if (!a) return;
    e.preventDefault();
    return asActor("key", () => act(a));
  }
  if (e.metaKey || e.altKey) return;
  if (e.target === $("name")) {
    if (e.key === "Enter" || e.key === "Escape") {
      asActor("key", () => {
        setName();
        e.target.blur();
      });
      e.preventDefault();
    }
    return;
  }
  if (/INPUT|SELECT|TEXTAREA/.test(e.target.tagName)) return;
  const k = e.key.length === 1 ? e.key.toLowerCase() : e.key.toLowerCase(),
    a = KM && KM.keys[preset()][k];
  if (!a) return;
  e.preventDefault();
  asActor("key", () => act(a));
}
