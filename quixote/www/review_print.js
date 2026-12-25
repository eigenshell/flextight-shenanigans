// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const PRINT_NOT_READ = "the frames' colour settings could not be read: reload the page";
const kOf = (n) => kk[n] || [0, 0, 0, 0],
  toneOf = (n) => tones[n] || [0, 0, 0, 0],
  turnOf = (n) => turns[n] || 0;
async function printSync() {
  const G = (printEditGenerations = noPrintEdits());
  nm = {};
  kk = {};
  tones = {};
  turns = {};
  let ps;
  try {
    ps = await ft("printState");
  } catch (e) {
    st(textForUser(e, PRINT_NOT_READ), 1);
    return;
  }
  if (printEditGenerations !== G) return;
  for (const p of ps) {
    nm[p.n] = p.name;
    kk[p.n] = p.cmyd;
    tones[p.n] = p.tone;
    turns[p.n] = p.rot;
  }
  G.isPrintRead = 1;
}
const scanStockId = () => scanFacts().emulsion;
function printOpen(sc) {
  const p = lastScanStep.then(() => ft("printOpen", sc));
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
    st(textForUser(e, "the film and paper choices could not load: reload the page"), 1);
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
    opt("", em.papers ? "No paper" : "No papers for this film", !f.paper),
    ...fit.map((p) => opt(p.id, p.name, p.id === f.paper)),
  );
  $("ppaper").disabled = !fit.length;
  if (frame(sel)) keys(sel);
}
async function setFilm(op, id) {
  preDrop();
  try {
    const dropped = await ft(op, id);
    if (op === "printEmulsion" && dropped > 0)
      st(dropped + " frame(s) lost clicks this film cannot take", 1);
  } catch (e) {
    st(textForUser(e, op === "printPaper" ? "this paper could not be chosen" : "this film could not be chosen"), 1);
  }
  await printSync();
  await filmCtrls();
  scanSave();
  drawStrip();
  redraw();
}
async function readPrint(n) {
  const generationsAsked = printEditGenerations,
    clicksGenerationAsked = generationsAsked.k[n],
    toneGenerationAsked = generationsAsked.tone[n],
    turnGenerationAsked = generationsAsked.t[n];
  let k, tone, r;
  try {
    k = await ft("printGet", n);
    tone = await ft("printGetTone", n);
    r = await ft("rotation", n);
  } catch (e) {
    st(textForUser(e, PRINT_NOT_READ), 1);
    return;
  }
  const isPrintLeftBehind = printEditGenerations !== generationsAsked;
  if (isPrintLeftBehind) return;
  const clicksUnchangedSinceAsked = generationsAsked.k[n] === clicksGenerationAsked,
    toneUnchangedSinceAsked = generationsAsked.tone[n] === toneGenerationAsked,
    turnUnchangedSinceAsked = generationsAsked.t[n] === turnGenerationAsked;
  if (clicksUnchangedSinceAsked) kk[n] = k;
  if (toneUnchangedSinceAsked) tones[n] = tone;
  if (turnUnchangedSinceAsked) turns[n] = r;
}
function countEditOnlyOnceThePrintIsRead(n, f) {
  if (!n || !printEditGenerations.isPrintRead) return 0;
  printEditGenerations[f][n] = (printEditGenerations[f][n] || 0) + 1;
  return 1;
}
async function resync(n, e) {
  await readPrint(n);
  if (n === sel) {
    keys(n);
    redraw();
  }
  st(textForUser(e, "frame " + n + ": this change could not be made: nothing changed"), 1);
}
function printMoved(n) {
  if (n === sel) keys(n);
  redraw();
  scanSave();
  drawMarks();
}
function setClicks(n, clicks) {
  if (!frame(n) || !countEditOnlyOnceThePrintIsRead(n, "k")) return;
  kk[n] = clicks;
  ft("clicks", n, clicks).catch((e) => resync(n, e));
  printMoved(n);
}
function setTone(n, tone) {
  if (!frame(n) || !countEditOnlyOnceThePrintIsRead(n, "tone")) return;
  tones[n] = tone;
  ft("tone", n, tone).catch((e) => resync(n, e));
  printMoved(n);
}
function click(i, d) {
  preDrop();
  setClicks(sel, kOf(sel).with(i, kOf(sel)[i] + d));
}
function moveSlider(list, i, value) {
  preDrop();
  if (list === "tone") setTone(sel, toneOf(sel).with(i, value));
  else setClicks(sel, kOf(sel).with(i, value));
  keys(sel);
}
function reset() {
  preDrop();
  setClicks(sel, PRINT_RESET.cmyd.slice());
  setTone(sel, PRINT_RESET.tone.slice());
}
function turn(d) {
  preDrop();
  const n = sel;
  if (!frame(n)) return;
  if (!countEditOnlyOnceThePrintIsRead(n, "t")) return;
  turns[n] = (turnOf(n) + d + 360) % 360;
  ft("rotate", n, turns[n]).catch((e) => resync(n, e));
  redraw();
  scanSave();
  drawMarks();
}
async function setName() {
  const n = sel,
    typed = $("name").value;
  if (!frame(n)) return;
  try {
    const named = await printRule("name", { strip: (await libPlace(cur)).folder, n, typed });
    await ft("setName", n, named.name);
    nm[n] = named.name;
    jobs();
    scanSave();
    st("");
  } catch (e) {
    st(textForUser(e, "frame " + n + ": the name could not be set"), 1);
  }
}
