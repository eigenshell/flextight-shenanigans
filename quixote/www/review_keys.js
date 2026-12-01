// SPDX-License-Identifier: GPL-2.0-or-later
// The keymaps (qwerty, dvorak) and the keys' actions.
// A part of the review screen: review.js lists the parts.
"use strict";

// keymaps (the engine's qx_keymap.c: qwerty and dvorak, matched on the
// typed character, a key's shifted symbol beside it; the same physical
// block in every preset): read once, then looked up at once (a key's
// default is stopped while its event is handled). null until the engine
// answers, which is before the review shows (its first call)
let KM = null;
ft("keymaps").then(
  (k) => (KM = k),
  (e) => st("keymaps: " + e.message, 1),
);
const preset = () => (KM && KM.keys[ls("keys")] ? ls("keys") : "qwerty");
// an action's first key in the active preset (its hint beside the control)
const keyFor = (a) => (KM && KM.hint[preset()][a]) || "";
function act(a) {
  const m = a.match(/^([cmyd])([+-])$/);
  if (m) return click("cmyd".indexOf(m[1]), m[2] === "+" ? 1 : -1);
  ({
    prev: () => step(-1),
    next: () => step(1),
    first: () => frames[0] && pick(frames[0].n),
    last: () => frames.length && pick(frames[frames.length - 1].n),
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
    peek: () => sel && frameSet(sel, ppiOf(sel), peekOf(sel) ? 0 : 1),
    "undo-edit": () => undoEdit(-1),
    "redo-edit": () => undoEdit(1),
    keys: keymap,
    esc: () => {
      if (!$("km").hidden) return keymap();
      if (startT) cancelStart();
    },
  })[a]();
}
function keymap() {
  const k = $("km");
  if (!k.hidden) {
    k.hidden = true;
    return;
  }
  // the engine's rows: each action's keys and what it does
  const p = preset(),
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
    ls("keys", $("kp").value);
    k.hidden = true;
    keymap();
    if (frame(sel)) keys(kOf(sel));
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
  // a preset's own Ctrl table, checked before the browser keeps the key:
  // Ctrl-Z inside a field stays the browser's
  if (e.ctrlKey && !e.metaKey && !e.altKey) {
    const t = (KM && KM.ctrl[preset()]) || {},
      // some platforms report Ctrl-Shift-Z as "z" with shiftKey
      key = e.shiftKey && e.key.toLowerCase() === "z" ? "Z" : e.key,
      a = inField ? "" : t[key];
    if (!a) return;
    e.preventDefault();
    return act(a);
  }
  if (e.metaKey || e.altKey) return;
  if (e.target === $("name")) {
    if (e.key === "Enter" || e.key === "Escape") {
      setName();
      e.target.blur();
      e.preventDefault();
    }
    return;
  }
  if (/INPUT|SELECT|TEXTAREA/.test(e.target.tagName)) return;
  const k = e.key.length === 1 ? e.key.toLowerCase() : e.key.toLowerCase(),
    a = KM && KM.keys[preset()][k];
  if (!a) return;
  e.preventDefault();
  act(a);
}
