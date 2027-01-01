// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const LETTERS_IN_THE_ALPHABET = 26,
  BASES_A_FRAMES_RESCANS_TAKE_TURNS_WITH = 2;
let firstFrameOfThePreviewShown = 0,
  recordWatchedOrNull = null;
function letterOfPlace(placeFrom0) {
  let letters = "";
  for (let left = placeFrom0; left >= 0; left = Math.floor(left / LETTERS_IN_THE_ALPHABET) - 1)
    letters = String.fromCharCode("A".charCodeAt(0) + (left % LETTERS_IN_THE_ALPHABET)) + letters;
  return letters;
}
const recordShownOrNull = () => openScan || recordWatchedOrNull,
  recordedFrames = (scanOrNull) => (scanOrNull ? scanOrNull.frames : []),
  firstFrameOf = (scanOrNull) =>
    (scanOrNull && scanOrNull.first_frame) || firstFrameOfThePreviewShown ||
    Math.min(...[...frames, ...recordedFrames(scanOrNull)].map(({ n }) => n)),
  letterIn = (scanOrNull, n) => letterOfPlace(Math.max(0, n - firstFrameOf(scanOrNull))),
  numberIn = (scanOrNull, n) => recordedFrames(scanOrNull).find((f) => f.n === n)?.number ?? null,
  labelIn = (scanOrNull, n) => String(numberIn(scanOrNull, n) ?? letterIn(scanOrNull, n));
const frameNumberOrNull = (n) => numberIn(recordShownOrNull(), n),
  frameLetter = (n) => letterIn(recordShownOrNull(), n),
  frameLabel = (n) => labelIn(recordShownOrNull(), n),
  frameSaid = (n) => "frame " + frameLabel(n),
  frameLabels = () =>
    Object.fromEntries([...frames, ...recordedFrames(recordShownOrNull())].map(({ n }) => [n, frameLabel(n)]));
function frameLabelShow(element, n, text = frameLabel(n)) {
  element.textContent = text;
  element.classList.toggle("letter", frameNumberOrNull(n) === null);
}
function frameLabelsShow() {
  jobs();
  drawMarks();
  if (frame(sel)) pickedFrameLabelShow(sel);
}

let lastNumbersStep = Promise.resolve();
const writerThatNumbered = new Map(),
  writerThatNumberedKey = (scanId, n) => scanId + " " + n;
function inNumbersTurn(run) {
  const step = lastNumbersStep.then(run);
  lastNumbersStep = step.catch(() => {});
  return step;
}
async function numbersInTheFolder(scanId, scan) {
  const { folder } = await libPlace(scanId),
    { names, records } = await libReadBelow(Infinity, folder),
    others = records.filter((record) => record.id !== scanId).flatMap((record) => record.scan.frames);
  return {
    names,
    held: [...others, ...scan.frames].filter((f) => f.number !== null).map(({ n, number }) => ({ n, number })),
    prefixes: [...new Set((await libRule("previews", { folder, names })).previews.map(({ prefix }) => prefix))],
  };
}
async function isAnyFileNumbered(dirs, prefixes, number) {
  for (const prefix of new Set([dirs.prefix, ...prefixes])) {
    const { names } = await ft("frameNames", prefix, number);
    for (const base of names.slice(0, BASES_A_FRAMES_RESCANS_TAKE_TURNS_WITH))
      for (const [dir, ending] of [[dirs.raw, ".dng"], [dirs.out, ".jpg"], [dirs.thumbs, ".jpg"]])
        if (await folderHas(dir, base + ending)) return true;
  }
  return false;
}
const inFilmOrder = (numbers) => {
  const placeOnTheFilm = new Map(frames.map(({ n }, place) => [n, place]));
  return [...numbers].sort((a, b) => (placeOnTheFilm.get(a) ?? a) - (placeOnTheFilm.get(b) ?? b) || a - b);
};
const numbersLoggedAs = (q, n) => {
  const { line, focusChosenLine } = scanLogTaskOf(q.boot, q.id);
  return (topic, number) => scanLog(q.s, topic, { frame: n, letter: frameLetter(n), number }, [line, focusChosenLine]);
};
async function numbersChosen(unnumbered, dirs, { names, held, prefixes }) {
  const taken = held.map(({ number }) => number),
    chosen = [];
  for (const n of unnumbered) {
    let number;
    do {
      ({ number } = await libRule("next_number", { names, held: taken }));
      taken.push(number);
    } while (await isAnyFileNumbered(dirs, prefixes, number));
    chosen.push({ n, number });
  }
  return chosen;
}
const NUMBER_NOT_SAVED = "its number could not be saved to the scan's folder: scan it again";
function framesNumberBeforeTheirFilesAreMade(q, toNumber) {
  const scan = openScan;
  return inNumbersTurn(async () => {
    if (openScanId !== q.s || openScan !== scan) throw new Error("another scan opened");
    for (const n of toNumber) writerThatNumbered.set(writerThatNumberedKey(q.s, n), q);
    const unnumbered = inFilmOrder(toNumber.filter((n) => numberIn(scan, n) === null));
    if (!unnumbered.length) return;
    const chosen = await numbersChosen(unnumbered, q.dir, await numbersInTheFolder(q.s, scan));
    if (openScan !== scan || !(await scanChange({ op: "number", frames: chosen }))) throw new Error(NUMBER_NOT_SAVED);
    const isSaved = await scanSave();
    if (!isSaved || openScan !== scan) {
      if (openScan === scan) for (const { n } of chosen.toReversed()) await scanChange({ op: "give_back", n });
      throw new Error(NUMBER_NOT_SAVED);
    }
    for (const { n, number } of chosen) numbersLoggedAs(q, n)("frame.numbered", number);
    frameLabelsShow();
  });
}
function numbersOfNothingKeptGiveBack(q) {
  const scan = openScan;
  if (openScanId !== q.s || !q.dir) return Promise.resolve([]);
  return inNumbersTurn(async () => {
    const isNumberedByIt = (n) => writerThatNumbered.get(writerThatNumberedKey(q.s, n)) === q,
      hasNoFile = ({ raw, out, earlier }) => !raw && !out && !earlier.length,
      givenBack = [];
    if (openScan !== scan) return givenBack;
    const fromTheHighest = scan.frames.filter((f) => f.number !== null && q.todo.includes(f.n) && isNumberedByIt(f.n) && hasNoFile(f))
      .map(({ n, number }) => ({ n, number })).sort((a, b) => b.number - a.number);
    for (const { n, number } of fromTheHighest) {
      const { names, held, prefixes } = await numbersInTheFolder(q.s, scan),
        heldByOthers = held.filter((other) => other.number !== number).map((other) => other.number),
        { free } = await libRule("number_free", { number, names, held_by_others: heldByOthers });
      if (!free || openScan !== scan || (await isAnyFileNumbered(q.dir, prefixes, number))) break;
      if (!(await scanChange({ op: "give_back", n }))) break;
      givenBack.push(n);
      numbersLoggedAs(q, n)("frame.number_given_back", number);
    }
    if (givenBack.length) {
      scanSave();
      frameLabelsShow();
    }
    return givenBack;
  }).catch((e) => {
    logSay("writer", "numbers not given back: " + errText(e), q.s);
    return [];
  });
}
