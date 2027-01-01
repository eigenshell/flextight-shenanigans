// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const NOT_READ = "unknown";
const boxesKeptByTheEngine = new WeakMap();
const frameBox = (f) => boxesKeptByTheEngine.get(f) || [f.x, f.y, f.w, f.h];
const frameBoxes = (numbersOrNull = null) =>
  Object.fromEntries(frames.filter((f) => !numbersOrNull || numbersOrNull.includes(f.n)).map((f) => [f.n, frameBox(f)]));
const BOX_ROUNDING_PREVIEW_PX = 0.1;
const isSameBox = (box, other) =>
  Array.isArray(box) && Array.isArray(other) && box.every((side, at) => Math.abs(side - other[at]) <= BOX_ROUNDING_PREVIEW_PX);
function changedBoxes(before, after, numbersOfTheEdit = []) {
  const isLeftAloneAndNotKnown = (n) =>
      n in before && n in after && [before[n], after[n]].includes(NOT_READ) && !numbersOfTheEdit.includes(Number(n)),
    isChanged = (n) => !isLeftAloneAndNotKnown(n) && !isSameBox(before[n], after[n]),
    onlyChanged = (boxes) => Object.fromEntries(Object.entries(boxes).filter(([n]) => isChanged(n)));
  return { before: onlyChanged(before), after: onlyChanged(after) };
}

function scanLogIsMadeAfter(entry, other) {
  const wereBothMadeHere = entry.order > 0 && other.order > 0;
  if (wereBothMadeHere) return entry.order > other.order;
  if (!entry.id || !other.id) return !entry.id;
  return (entry.id.block - other.id.block || entry.id.line - other.id.line) > 0;
}
const TOPICS_THAT_ALWAYS_SET_THE_BOX = ["frame.detected", "frame.changed"],
  TOPICS_THAT_MAY_SET_THE_BOX = ["frame.moved", "frame.split", "frame.merged", "frame.added"],
  TOPICS_THAT_MAY_SET_ANY_BOX = ["edit.undone", "edit.redone"];
const linesThatSetABox = new Map();
const boxKey = (scanId, n) => JSON.stringify([scanId, n]);
function boxesAreSetBy(entry, scanId, numbers) {
  for (const n of numbers) linesThatSetABox.set(boxKey(scanId, n), entry);
}
function latestBoxLine(n, scanId = openScanId || cur) {
  const last = [linesThatSetABox.get(boxKey(scanId, n)), ...TOPICS_THAT_ALWAYS_SET_THE_BOX.map((topic) => scanLogLatest(scanId, topic, n))]
      .reduce((latest, entry) => (entry && (!latest || scanLogIsMadeAfter(entry, latest)) ? entry : latest), null),
    mayHaveSetTheBox = [...TOPICS_THAT_MAY_SET_THE_BOX.map((topic) => scanLogLatest(scanId, topic, n)),
      ...TOPICS_THAT_MAY_SET_ANY_BOX.map((topic) => scanLogLatest(scanId, topic))],
    isOnlyReadBack = (entry) => !!entry && !entry.order,
    isUnsure = !!last && mayHaveSetTheBox.some((entry) => isOnlyReadBack(entry) && scanLogIsMadeAfter(entry, last));
  return isUnsure ? null : last;
}

const PRINT_TOPICS = { colour: "frame.colour", tone: "frame.tone", paper: "paper.chosen" };
const linesThatSetThePrint = new Map();
const printKey = (scanId, n, topic) => JSON.stringify([scanId, n, topic]);
function printIsSetBy(entry, scanId) {
  const { topic, fields: { frame, changed } } = entry,
    isSet = Object.values(PRINT_TOPICS).includes(topic) && changed !== false;
  if (isSet) linesThatSetThePrint.set(printKey(scanId, frame, topic), entry);
  return entry;
}
const linesOfThePrintUsed = (scanId, n, used) =>
  Object.entries(PRINT_TOPICS).map(([name, topic]) => [used[name], linesThatSetThePrint.get(printKey(scanId, n, topic))])
    .filter(([value, entry]) => entry && isSameValue(entry.fields.kept ?? entry.fields.to, value))
    .map(([, entry]) => entry);

const isSameValue = (from, to) => from !== undefined && JSON.stringify(from) === JSON.stringify(to);
function actionTaken(topic, asked = {}, by = actedBy()) {
  const scanId = openScanId || cur,
    libraryOfTheOpenScan = () => openScan && libraryByScan.get(openScan),
    library = libraryOfTheOpenScan();
  let isWritten = false;
  const write = (outcome, causes) => {
    if (isWritten || !scanId) return null;
    isWritten = true;
    const fields = { ...asked, ...outcome },
      { frame, from, to, kept, changed } = fields,
      isChanged = changed ?? !isSameValue(from, kept ?? to);
    return printIsSetBy(scanLog(scanId, topic, { ...fields, frame: frame || undefined, by, changed: isChanged ? undefined : false },
                                new Set(causes)), scanId);
  };
  return {
    scanId, by,
    isOfTheOpenScan: () => (openScanId || cur) === scanId && libraryOfTheOpenScan() === library,
    done: (outcome = {}, causes = []) => write(outcome, causes),
    notDone: (outcome = {}, causes = []) => write({ ...outcome, changed: false }, causes),
  };
}

const linesOfDragsUnderWay = new Set();
const dragBegun = () => ({ line: null });
function dragLineWriteOnceSettled(line) {
  if (linesOfDragsUnderWay.has(line) || line.stepsUnderWay) return;
  const { action, from, isAnyMade, isLastMade, refused, last } = line,
    engineKept = last.from;
  if (isLastMade) action.done({ ...last, from });
  else if (isAnyMade) action.done({ ...last, from, refused, kept: engineKept });
  else action.notDone({ ...last, refused });
}
function dragLineOver(line) {
  if (linesOfDragsUnderWay.delete(line)) dragLineWriteOnceSettled(line);
}
function dragsOver() {
  for (const line of [...linesOfDragsUnderWay]) dragLineOver(line);
}
function dragOver(drag) {
  if (drag.line) dragLineOver(drag.line);
}
function actionOrStepOfADrag(dragOrNull, about, actionBegun) {
  if (!dragOrNull) {
    dragsOver();
    return actionBegun();
  }
  const goesOn = linesOfDragsUnderWay.has(dragOrNull.line) && dragOrNull.line.about === about;
  if (!goesOn) {
    dragOver(dragOrNull);
    dragOrNull.line = { about, action: actionBegun(), stepsUnderWay: 0, from: undefined, last: null, isAnyMade: false, isLastMade: false, refused: undefined };
    linesOfDragsUnderWay.add(dragOrNull.line);
  }
  const { line } = dragOrNull;
  line.stepsUnderWay++;
  const settled = (isMade, outcome) => {
    const isPrintNotRead = !isMade && outcome.from === NOT_READ,
      isAnyStepOnAReadPrint = !!line.last && line.last.from !== NOT_READ;
    if (isMade && !line.isAnyMade) Object.assign(line, { from: outcome.from, isAnyMade: true });
    if (!isPrintNotRead || !isAnyStepOnAReadPrint)
      Object.assign(line, { last: outcome, isLastMade: isMade, refused: isMade ? undefined : outcome.refused ?? line.refused });
    line.stepsUnderWay--;
    dragLineWriteOnceSettled(line);
  };
  return { done: (outcome) => settled(true, outcome), notDone: (outcome) => settled(false, outcome) };
}
addEventListener("hashchange", dragsOver);

async function orNotDone(action, plainText, run) {
  try {
    return await run();
  } catch (e) {
    action.notDone({ refused: textForUser(e, plainText) });
    throw e;
  }
}
