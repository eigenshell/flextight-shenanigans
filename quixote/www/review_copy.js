// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const slidersOf = (n) => ({ n, cmyd: kOf(n), tone: toneOf(n) }),
  copyFactsFrom = (source) => ({ n: source, frames: frames.map(({ n }) => slidersOf(n)) }),
  copyFacts = () => copyFactsFrom(sel),
  hasSlidersOf = (n, { cmyd, tone }) => isSameValue(kOf(n), cmyd) && isSameValue(toneOf(n), tone);
async function slidersSetOn(n, { cmyd, tone }, by, more = {}) {
  const sent = [[COLOUR, cmyd], [TONE, tone]].filter(([{ valueOf }, to]) => !isSameValue(valueOf(n), to)).map(([setting, to]) => {
    const { topic, op, generation, keep } = setting,
      edit = actionTaken(topic, { frame: n, ...more }, by),
      from = printNow(setting, n);
    if (!mayEditThePrint(n, generation)) {
      edit.notDone({ from, to });
      return false;
    }
    keep(n, to);
    return sendEdit(edit, op, n, from, to);
  });
  return (await Promise.all(sent)).every(Boolean);
}
async function slidersSetOnFrames(settings, by, more) {
  preDrop();
  const set = settings.map((sliders) => slidersSetOn(sliders.n, sliders, by, more));
  printMoved(sel);
  const isSet = await Promise.all(set);
  return settings.filter((sliders, at) => isSet[at]);
}
function copyToOtherFrames() {
  const by = actedBy(),
    source = sel,
    scan = openScan,
    s = cur,
    isLeft = () => cur !== s || openScan !== scan;
  dragsOver();
  return inTurn(async () => {
    if (isLeft()) return;
    const plan = await copyPlanUntilFactsHold(() => copyFactsFrom(source));
    if (isLeft()) return;
    if (plan.why) {
      st(plan.why, 1);
      return;
    }
    const { cmyd, tone } = slidersOf(source),
      before = plan.to.map(slidersOf),
      copied = await slidersSetOnFrames(plan.to.map((n) => ({ n, cmyd, tone })), by, { copied_from: source });
    if (isLeft()) return;
    if (copied.length && scan && ctl()) {
      const numbers = copied.map(({ n }) => n);
      await undoPush({ op: "copy", text: "", nums: numbers, copy: { source, cmyd, tone, before: before.filter(({ n }) => numbers.includes(n)) } });
    }
    if (copied.length === plan.to.length) st(copiedSaid(copied.length, plan.left));
  }).catch((e) => st(textForUser(e, "the colour and tone could not be copied"), 1));
}
async function copyTakenBack({ source, cmyd, tone, before }, step) {
  const isStillAsCopied = ({ n }) => !!frame(n) && hasSlidersOf(n, { cmyd, tone }),
    toSet = before.filter(isStillAsCopied),
    set = await slidersSetOnFrames(toSet, step.by, { copy_undone_from: source }),
    left = before.length - toSet.length;
  step.done({ edit: "copy", frames: set.map(({ n }) => n), changed: set.length > 0 });
  if (set.length === toSet.length)
    st("copy taken back on " + countedFrames(set.length) + (left ? "; " + countedFrames(left) + " left, changed since" : ""));
}
async function copyMadeAgain({ source, cmyd, tone, before }, step) {
  const copyAsked = () => ({ n: source, frames: [{ n: source, cmyd, tone }, ...before.filter(({ n }) => frame(n)).map(({ n }) => slidersOf(n))] }),
    { to, left } = await copyPlanUntilFactsHold(copyAsked),
    set = await slidersSetOnFrames(to.map((n) => ({ n, cmyd, tone })), step.by, { copied_from: source });
  step.done({ edit: "copy", frames: set.map(({ n }) => n), changed: set.length > 0 });
  if (set.length === to.length) st(copiedSaid(set.length, left));
}
