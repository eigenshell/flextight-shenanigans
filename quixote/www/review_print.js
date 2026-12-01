// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const filmOf = (id) =>
  (ems.find((e) => e.id === id) || {}).mode === "slide" ? "slide" : "neg";
const kOf = (n) => kk[n] || [0, 0, 0, 0],
  turnOf = (n) => turns[n] || 0;
async function printSync() {
  const G = (printEditGenerations = { k: {}, t: {} });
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
  if (printEditGenerations !== G) return;
  for (const p of ps) {
    nm[p.n] = p.name;
    kk[p.n] = p.cmyd;
    turns[p.n] = p.rot;
  }
  G.ok = 1;
}
const scanStockId = () =>
  (openScan && openScan.stock) || (ems.find((e) => e.mode === "negative") || ems[0]).id;
function printFrom(sc) {
  const p = lastScanStep.then(() => ft("printFrom", sc));
  lastScanStep = p.catch(() => null);
  return p;
}
let papers = null,
  filmPaperKey = "";
async function filmCtrls() {
  let f;
  try {
    papers = papers || (await ft("papers"));
    f = await ft("printFilm");
  } catch (e) {
    st(e.message, 1);
    return;
  }
  filmPaperKey = f.emulsion + "+" + f.paper;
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
async function readPrint(n) {
  const generationsAsked = printEditGenerations,
    clicksGenerationAsked = generationsAsked.k[n],
    turnGenerationAsked = generationsAsked.t[n];
  let k, r;
  try {
    k = await ft("printGet", n);
    r = await ft("rotation", n);
  } catch (e) {
    st(e.message, 1);
    return;
  }
  const isPrintLeftBehind = printEditGenerations !== generationsAsked;
  if (isPrintLeftBehind) return;
  const clicksUnchangedSinceAsked = generationsAsked.k[n] === clicksGenerationAsked,
    turnUnchangedSinceAsked = generationsAsked.t[n] === turnGenerationAsked;
  if (clicksUnchangedSinceAsked) kk[n] = k;
  if (turnUnchangedSinceAsked) turns[n] = r;
}
// a change to frame n by the page (f: "k" clicks, "t" turn): none until
// the print is read (one made before would overwrite the saved clicks
// and turn)
function change(n, f) {
  if (!n || !printEditGenerations.ok) return 0;
  printEditGenerations[f][n] = (printEditGenerations[f][n] || 0) + 1;
  return 1;
}
async function resync(n, e) {
  await readPrint(n);
  if (n === sel) {
    keys(kOf(n));
    redraw();
  }
  st(e.message, 1);
}
function click(i, d) {
  preDrop();
  const n = sel;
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
