// SPDX-License-Identifier: GPL-2.0-or-later
// The engine's print of the strip: film and paper, each frame's clicks,
// turn and name, kept in the page's maps.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

const filmOf = (id) =>
  (ems.find((e) => e.id === id) || {}).mode === "slide" ? "slide" : "neg";
// a frame's clicks and turn as the page holds them (the print: kk,
// turns); the engine is told after, in order
const kOf = (n) => kk[n] || [0, 0, 0, 0],
  turnOf = (n) => turns[n] || 0;
// the engine's print into the page's maps (names, clicks, turns), once
// after it loads; setName, click and turn keep them current. A new gen:
// reads sent before are dropped; no change until it is read (gen.ok),
// none if the read fails
async function printSync() {
  const G = (gen = { k: {}, t: {} });
  nm = {};
  kk = {};
  turns = {};
  let ps;
  try {
    ps = await ft("printState");
  } catch (e) {
    st(e.message, 1);
    return;
  }
  if (gen !== G) return;
  for (const p of ps) {
    nm[p.n] = p.name;
    kk[p.n] = p.cmyd;
    turns[p.n] = p.rot;
  }
  G.ok = 1;
}
// the scan's film (its print's stock)
const emOf = () =>
  (scan && scan.stock) || (ems.find((e) => e.mode === "negative") || ems[0]).id;
// the engine's print from the scan: its stock and look, each frame's
// clicks, turn and name (the print setters; no print text is kept)
async function printFrom(sc) {
  await ft("printNew", sc.stock);
  if (sc.look) await ft("printPaper", sc.look);
  for (const f of sc.frames) {
    if (f.cmyd.some((k) => k !== 0)) await ft("clicks", f.n, f.cmyd);
    if (f.rotate) await ft("rotate", f.n, f.rotate);
    if (f.name) await ft("setName", f.n, f.name);
  }
}
// the print's film and paper: the film among the emulsions of the
// scan's own film type (a negative strip never prints as a slide), the
// paper among those that print it ("" = the stock's own print)
let papers = null,
  // the print's film and paper as last read: part of the Invert
  // print's key (a new paper prints the strip again)
  filmKey = "";
async function filmCtrls() {
  let f;
  try {
    papers = papers || (await ft("papers"));
    f = await ft("printFilm");
  } catch (e) {
    st(e.message, 1);
    return;
  }
  filmKey = f.emulsion + "+" + f.paper;
  film = f;
  const em = ems.find((e) => e.id === f.emulsion) || {},
    opt = (v, t, on) => {
      const o = document.createElement("option");
      o.value = v;
      o.textContent = t;
      o.selected = on;
      return o;
    };
  $("pfilm").replaceChildren(
    ...ems
      .filter((e) => e.mode === em.mode)
      .map((e) => opt(e.id, e.name, e.id === f.emulsion)),
  );
  const fit = em.papers ? papers.filter((p) => p.modes.includes(em.mode)) : [];
  $("ppaper").replaceChildren(
    opt("", em.papers ? "The stock's own print" : "No papers for this film", !f.paper),
    ...fit.map((p) => opt(p.id, p.name, p.id === f.paper)),
  );
  $("ppaper").disabled = !fit.length;
}
// a new film or paper: the engine told, the clicks read back (a film
// drops clicks it cannot take), the scan saved, the prints redrawn
async function setFilm(op, id) {
  preDrop();
  try {
    const dropped = await ft(op, id);
    if (op === "printEmulsion" && dropped > 0)
      st(dropped + " frame(s) lost clicks this film cannot take", 1);
  } catch (e) {
    st(e.message, 1);
  }
  await printSync();
  await filmCtrls();
  if (frame(sel)) keys(kOf(sel));
  scanSave();
  drawStrip();
  redraw();
}
// a frame's clicks and turn read from the engine (gen: the page's
// changes to them, per print read, k clicks and t turn); a change made
// while the reads were in flight is newer than their answer, which is
// dropped for that field; an answer for a scan (or a read of the print)
// left behind is dropped; a read that fails sets nothing
async function readPrint(n) {
  const G = gen,
    gk = G.k[n],
    gt = G.t[n];
  let k, r;
  try {
    k = await ft("printGet", n);
    r = await ft("rotation", n);
  } catch (e) {
    st(e.message, 1);
    return;
  }
  if (gen !== G) return;
  if (G.k[n] === gk) kk[n] = k;
  if (G.t[n] === gt) turns[n] = r;
}
// a change to frame n by the page (f: "k" clicks, "t" turn): none until
// the print is read (one made before would overwrite the saved clicks
// and turn)
function change(n, f) {
  if (!n || !gen.ok) return 0;
  gen[f][n] = (gen[f][n] || 0) + 1;
  return 1;
}
// the engine refused a click or a turn: its real state read back
async function resync(n, e) {
  await readPrint(n);
  if (n === sel) {
    keys(kOf(n));
    redraw();
  }
  st(e.message, 1);
}
// clicks and turns: the page's state and #keys at once, the engine told
// in order (the worker runs calls in order), one render for the latest
function click(i, d) {
  preDrop();
  const n = sel;
  // the selected frame gone (a merge, an undo): nothing to change
  if (!frame(n)) return;
  if (!change(n, "k")) return;
  const k = kOf(n).slice();
  k[i] += d;
  kk[n] = k;
  keys(k);
  ft("clicks", n, k).catch((e) => resync(n, e));
  redraw();
  scanSave();
  drawMarks();
}
function reset() {
  preDrop();
  const n = sel;
  // the selected frame gone (a merge, an undo): nothing to change
  if (!frame(n)) return;
  if (!change(n, "k")) return;
  kk[n] = [0, 0, 0, 0];
  keys(kk[n]);
  ft("clicks", n, kk[n]).catch((e) => resync(n, e));
  redraw();
  scanSave();
  drawMarks();
}
function turn(d) {
  preDrop();
  const n = sel;
  // the selected frame gone (a merge, an undo): nothing to change
  if (!frame(n)) return;
  if (!change(n, "t")) return;
  turns[n] = (turnOf(n) + d + 360) % 360;
  ft("rotate", n, turns[n]).catch((e) => resync(n, e));
  redraw();
  scanSave();
  drawMarks();
}
async function setName() {
  const n = sel,
    v = $("name").value.trim();
  try {
    await ft("setName", n, v === autoName(n) ? "" : v);
    nm[n] = v === autoName(n) ? "" : v;
    jobs();
    scanSave();
    st("");
  } catch (e) {
    st(e.message, 1);
  }
}
