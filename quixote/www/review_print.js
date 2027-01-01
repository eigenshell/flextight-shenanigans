// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const PRINT_NOT_READ = "the frames' colour settings could not be read: reload the page";
const kOf = (n) => kk[n] || [0, 0, 0, 0],
  toneOf = (n) => tones[n] || [0, 0, 0, 0],
  turnOf = (n) => turns[n] || 0,
  paperOf = (n) => framePapers[n] ?? ((film || openScan || {}).paper || "");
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
  framePapers = {};
  for (const p of ps) {
    nm[p.n] = p.name;
    kk[p.n] = p.cmyd;
    tones[p.n] = p.tone;
    turns[p.n] = p.rot;
    framePapers[p.n] = p.paper;
  }
  G.isPrintRead = 1;
  valuesTheEngineHas.clear();
}
const scanStockId = () => scanFacts().emulsion;
function printOpen(sc) {
  const p = lastScanStep.then(() => ft("printOpen", sc));
  lastScanStep = p.catch(() => null);
  return p;
}
let papers = null;
const papersRead = async () => (papers ??= await ft("papers")),
  emulsionOf = (id) => ems.find((e) => e.id === id) || {};
function papersOfFilm(emulsionId) {
  const { papers: takesPapers, mode } = emulsionOf(emulsionId);
  return takesPapers ? (papers || []).filter((p) => p.modes.includes(mode)) : [];
}
const doesFilmPrintOn = (emulsionId, paper) => !paper || papersOfFilm(emulsionId).some(({ id }) => id === paper);
function framesStartOnPaper(emulsionId) {
  const lastPicked = ls("paper") || "";
  return doesFilmPrintOn(emulsionId, lastPicked) ? lastPicked : "";
}
const paperPicked = (paper) => ls("paper", paper);
function paperCtrl(n) {
  const s = $("ppaper");
  s.value = paperOf(n);
  s.disabled = !frame(n) || s.options.length < 2;
}
async function filmCtrls() {
  let f;
  try {
    await papersRead();
    f = await ft("printFilm");
  } catch (e) {
    st(textForUser(e, "the film and paper choices could not load: reload the page"), 1);
    return;
  }
  film = f;
  const em = emulsionOf(f.emulsion),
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
  $("ppaper").replaceChildren(
    opt("", em.papers ? "No paper" : "No papers for this film"),
    ...papersOfFilm(f.emulsion).map((p) => opt(p.id, p.name)),
  );
  paperCtrl(sel);
  if (frame(sel)) keys(sel);
}
const readRightBefore = (op, valueOf) => ft(op).then(valueOf).catch(() => NOT_READ);
async function setFilm(id) {
  const choice = actionTaken("film.chosen", { to: id });
  preDrop();
  dragsOver();
  const chosenRightBefore = readRightBefore("printFilm", ({ emulsion }) => emulsion);
  try {
    const dropped = await ft("printEmulsion", id);
    choice.done({ from: await chosenRightBefore, frames_losing_clicks: dropped });
    if (dropped > 0)
      st(dropped + " frame(s) lost clicks this film cannot take", 1);
  } catch (e) {
    const refused = textForUser(e, "this film could not be chosen");
    choice.notDone({ from: await chosenRightBefore, refused });
    st(refused, 1);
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
    turnGenerationAsked = generationsAsked.t[n],
    paperGenerationAsked = generationsAsked.paper[n];
  let k, tone, r, paper;
  try {
    k = await ft("printGet", n);
    tone = await ft("printGetTone", n);
    r = await ft("rotation", n);
    paper = await ft("paperOfFrame", n);
  } catch (e) {
    st(textForUser(e, PRINT_NOT_READ), 1);
    return false;
  }
  const isPrintLeftBehind = printEditGenerations !== generationsAsked;
  if (isPrintLeftBehind) return true;
  const clicksUnchangedSinceAsked = generationsAsked.k[n] === clicksGenerationAsked,
    toneUnchangedSinceAsked = generationsAsked.tone[n] === toneGenerationAsked,
    turnUnchangedSinceAsked = generationsAsked.t[n] === turnGenerationAsked,
    paperUnchangedSinceAsked = generationsAsked.paper[n] === paperGenerationAsked;
  if (clicksUnchangedSinceAsked) kk[n] = k;
  if (toneUnchangedSinceAsked) tones[n] = tone;
  if (turnUnchangedSinceAsked) turns[n] = r;
  if (paperUnchangedSinceAsked) framePapers[n] = paper;
  return true;
}
function countEditOnlyOnceThePrintIsRead(n, f) {
  if (!n || !printEditGenerations.isPrintRead) return 0;
  printEditGenerations[f][n] = (printEditGenerations[f][n] || 0) + 1;
  return 1;
}
async function resync(n, refused) {
  const isReadBack = await readPrint(n);
  if (n === sel) {
    keys(n);
    redraw();
  }
  st(refused, 1);
  return isReadBack;
}
const valuesTheEngineHas = new Map();
function valueNow(op, n, valueOnThePage) {
  if (!printEditGenerations.isPrintRead) return NOT_READ;
  const known = valuesTheEngineHas.get(op + n);
  return known ? known.value : valueOnThePage;
}
const COLOUR = { topic: "frame.colour", op: "clicks", generation: "k", valueOf: kOf, keep: (n, cmyd) => (kk[n] = cmyd) },
  TONE = { topic: "frame.tone", op: "tone", generation: "tone", valueOf: toneOf, keep: (n, tone) => (tones[n] = tone) },
  PAPER = { topic: "paper.chosen", op: "framePaper", generation: "paper", valueOf: paperOf, keep: (n, paper) => (framePapers[n] = paper) };
const printNow = ({ op, valueOf }, n) => valueNow(op, n, valueOf(n)),
  turnNow = (n) => valueNow("rotate", n, turnOf(n)),
  nameNow = (n) => valueNow("setName", n, nm[n] || "");
async function sendEdit(edit, op, n, from, to) {
  const key = op + n,
    engine = valuesTheEngineHas.get(key) || { value: from, underWay: 0 };
  let isThePageRight = true,
    isMade = false;
  valuesTheEngineHas.set(key, engine);
  engine.underWay++;
  try {
    await ft(op, n, to);
    edit.done({ from: engine.value, to });
    engine.value = to;
    isMade = true;
  } catch (e) {
    const refused = textForUser(e, frameSaid(n) + ": this change could not be made: nothing changed");
    edit.notDone({ from: engine.value, to, refused });
    isThePageRight = await resync(n, refused);
  } finally {
    const isLast = --engine.underWay === 0;
    if (isLast && isThePageRight && valuesTheEngineHas.get(key) === engine) valuesTheEngineHas.delete(key);
  }
  return isMade;
}
function printMoved(n) {
  if (n === sel) keys(n);
  redraw();
  scanSave();
  drawMarks();
}
const clicksWithOneMore = (i, d) => kOf(sel).with(i, kOf(sel)[i] + d);
const clicksAfterReset = () => (PRINT_RESET ? PRINT_RESET.cmyd.slice() : null);
const colourStepSaid = (i, d) => ["cyan", "magenta", "yellow", "density"][i] + (d > 0 ? " +" : " ") + d;
const askedFrom = (from, to, step) => (from === NOT_READ && step ? { from, to: NOT_READ, step } : { from, to });
const click = (i, d) => printSet(COLOUR, clicksWithOneMore(i, d), colourStepSaid(i, d));
function reset() {
  const isToneChanged = !!PRINT_RESET && !isSameValue(toneOf(sel), PRINT_RESET.tone),
    isColourChanged = !isSameValue(kOf(sel), clicksAfterReset());
  if (isColourChanged || !isToneChanged) printSet(COLOUR, clicksAfterReset());
  if (isToneChanged) printSet(TONE, PRINT_RESET.tone.slice());
}
const colourNotTaken = (kOrNull, stepSaid) =>
  actionTaken("frame.colour", { frame: sel, ...askedFrom(printNow(COLOUR, sel), kOrNull || "reset", stepSaid) }).notDone();
const mayEditThePrint = (n, f) => !!frame(n) && !!countEditOnlyOnceThePrintIsRead(n, f);
function printSet(setting, valueOrNull, stepSaid, dragOrNull = null) {
  preDrop();
  const n = sel,
    { topic, op, generation, keep } = setting,
    edit = actionOrStepOfADrag(dragOrNull, JSON.stringify([openScanId || cur, n]), () => actionTaken(topic, { frame: n })),
    from = printNow(setting, n);
  if (valueOrNull === null || !mayEditThePrint(n, generation)) {
    edit.notDone(askedFrom(from, valueOrNull ?? "reset", stepSaid));
    return Promise.resolve(false);
  }
  keep(n, valueOrNull);
  const isMade = sendEdit(edit, op, n, from, valueOrNull);
  printMoved(n);
  return isMade;
}
async function paperPick(paper) {
  dragsOver();
  const isMade = printSet(PAPER, paper);
  paperCtrl(sel);
  drawStrip();
  if (await isMade) paperPicked(paper);
}
async function newFrameTakesPaper(n, paper) {
  const papers = framePapers;
  try {
    await ft("framePaper", n, paper);
    papers[n] = paper;
  } catch (e) {
    st(textForUser(e, frameSaid(n) + ": its paper could not be set"), 1);
  }
}
function moveSlider(list, i, value, dragOrNull) {
  const setting = list === "tone" ? TONE : COLOUR;
  printSet(setting, setting.valueOf(sel).with(i, value), sliderSaid(list, i, value), dragOrNull);
  keys(sel);
}
function turn(d) {
  preDrop();
  const n = sel,
    from = turnNow(n),
    to = (turnOf(n) + d + 360) % 360,
    turning = actionTaken("frame.turned", { frame: n, ...askedFrom(from, to, d) });
  if (!mayEditThePrint(n, "t")) {
    turning.notDone();
    return;
  }
  turns[n] = to;
  sendEdit(turning, "rotate", n, from, to);
  redraw();
  scanSave();
  drawMarks();
}
async function setName() {
  const n = sel,
    typed = $("name").value,
    naming = actionTaken("frame.named", { frame: n, from: nameNow(n), to: typed });
  if (!frame(n)) {
    naming.notDone();
    return;
  }
  let nameRightBefore = nameNow(n);
  try {
    const named = await printRule("name", { strip: (await libPlace(cur)).folder, n: frameNumberOrNull(n) ?? frameLetter(n), typed });
    if (!naming.isOfTheOpenScan()) return naming.notDone();
    nameRightBefore = readRightBefore("printState", (state) => (state.find((p) => p.n === n) || { name: "" }).name);
    await ft("setName", n, named.name);
    naming.done({ from: await nameRightBefore, kept: named.name === typed ? undefined : named.name });
    nm[n] = named.name;
    jobs();
    scanSave();
    st("");
  } catch (e) {
    const refused = textForUser(e, frameSaid(n) + ": the name could not be set");
    naming.notDone({ from: await nameRightBefore, refused });
    st(refused, 1);
  }
}
