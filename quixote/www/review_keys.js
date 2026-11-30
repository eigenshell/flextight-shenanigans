// SPDX-License-Identifier: GPL-2.0-or-later
// The keymaps (qwerty, dvorak) and the keys' actions.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// keymaps: presets matched on the typed character (a key's shifted
// symbol beside it); the same physical block in every preset
const COMMON = {
  arrowleft: "prev",
  arrowright: "next",
  home: "first",
  end: "last",
  enter: "confirm",
  x: "skip",
  backspace: "undo",
  0: "reset",
  escape: "esc",
  "?": "keys",
  "/": "keys",
};
const KEYMAPS = {
  qwerty: {
    q: "d+",
    a: "d-",
    w: "c+",
    s: "c-",
    e: "m+",
    d: "m-",
    r: "y+",
    f: "y-",
    t: "left",
    g: "right",
    n: "name",
    z: "zoom",
    c: "split-here",
    v: "merge-next",
    u: "res+",
    j: "res-",
    m: "peek",
    ctrl: { z: "undo-edit", Z: "redo-edit" },
  },
  dvorak: {
    "'": "d+",
    '"': "d+",
    a: "d-",
    ",": "c+",
    "<": "c+",
    o: "c-",
    ".": "m+",
    ">": "m+",
    e: "m-",
    p: "y+",
    u: "y-",
    y: "left",
    i: "right",
    b: "name",
    f: "zoom",
    j: "split-here",
    k: "merge-next",
    g: "res+",
    h: "res-",
    m: "peek",
    ctrl: { z: "undo-edit", Z: "redo-edit" },
  },
};
const ACT = {
  "c+": "C +",
  "c-": "C −",
  "m+": "M +",
  "m-": "M −",
  "y+": "Y +",
  "y-": "Y −",
  "d+": "D +",
  "d-": "D −",
  left: "turn left",
  right: "turn right",
  name: "edit the name",
  zoom: "zoom 1:1 / fit",
  prev: "previous frame",
  next: "next frame",
  first: "first frame",
  last: "last frame",
  confirm: "confirm, next",
  skip: "skip, next",
  undo: "back to pending",
  reset: "reset C/M/Y/D",
  esc: "close / leave",
  keys: "this keymap",
  "split-here": "split here",
  "merge-next": "merge with next",
  "undo-edit": "undo last edit",
  "redo-edit": "redo",
  "res+": "resolution up",
  "res-": "resolution down",
  peek: "focus peek on / off",
};
const preset = () => (KEYMAPS[ls("keys")] ? ls("keys") : "qwerty");
// an action's first key in the active preset (its hint beside the control)
function keyFor(a) {
  const p = preset(),
    m = Object.assign({}, COMMON, KEYMAPS[p]),
    k = Object.keys(m).find((x) => m[x] === a) || "";
  if (k) return { arrowleft: "←", arrowright: "→", enter: "Enter" }[k] || k;
  // the preset's Ctrl table: Ctrl+Z, Ctrl+Shift+Z
  const ctrl = KEYMAPS[p].ctrl || {},
    c = Object.keys(ctrl).find((x) => ctrl[x] === a);
  return c
    ? "Ctrl+" + (c !== c.toLowerCase() ? "Shift+" : "") + c.toUpperCase()
    : "";
}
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
  const p = preset(),
    m = Object.assign({}, KEYMAPS[p]),
    rows = [];
  const by = {};
  for (const [key, a] of Object.entries(Object.assign({}, COMMON, m))) {
    // the ctrl table's entries are not plain keys: they are read below
    if (typeof a !== "string") continue;
    (by[a] = by[a] || []).push(
      key.length > 1 ? key[0].toUpperCase() + key.slice(1) : key.toUpperCase(),
    );
  }
  for (const [key, a] of Object.entries(m.ctrl || {}))
    (by[a] = by[a] || []).push(
      "Ctrl+" +
        (key !== key.toLowerCase() ? "Shift+" : "") +
        key.toUpperCase(),
    );
  for (const a of Object.keys(ACT))
    if (by[a])
      rows.push(
        "<tr><td>" +
          by[a]
            .map((x) => "<kbd>" + x.replace(/</g, "&lt;") + "</kbd>")
            .join(" ") +
          "</td><td>" +
          ACT[a] +
          "</td></tr>",
      );
  k.innerHTML =
    '<div class="row"><b>Keys</b><select id="kp" aria-label="Keyboard layout">' +
    Object.keys(KEYMAPS)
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
    const t = KEYMAPS[preset()].ctrl || {},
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
    a = KEYMAPS[preset()][k] || COMMON[k];
  if (!a) return;
  e.preventDefault();
  act(a);
}
