// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const PRINT_SLIDERS = [
  { list: "cmyd", at: 0, name: "Cyan", end: 15, ends: "#e2453c,#cfc8b8,#19b5d8", isColourOnly: true, key: "c" },
  { list: "cmyd", at: 1, name: "Magenta", end: 15, ends: "#2fa84f,#cfc8b8,#d63fa5", isColourOnly: true, key: "m" },
  { list: "cmyd", at: 2, name: "Yellow", end: 15, ends: "#3a5be0,#cfc8b8,#f2cf1d", isColourOnly: true, key: "y" },
  { list: "cmyd", at: 3, name: "Density", end: 30, ends: "#fff,#cfc8b8,#111", key: "d", says: "the whole print lighter or darker" },
  { list: "tone", at: 0, name: "Blacks", end: 100, ends: "#000,#777", says: "how dark the deepest black is" },
  { list: "tone", at: 1, name: "Shadows", end: 100, ends: "#222,#999", says: "the dark tones; the deepest black stays" },
  { list: "tone", at: 2, name: "Highlights", end: 100, ends: "#777,#ddd", says: "the bright tones; the brightest white stays" },
  { list: "tone", at: 3, name: "Whites", end: 100, ends: "#aaa,#fff", says: "how bright the brightest white is" },
];
const TONE_END = 100;
const KEYS_THAT_MOVE_A_SLIDER = /^(Page(Up|Down)|Home|End)$/;
const PRINT_SLIDER_CSS = `.sl{display:grid;grid-template-columns:78px 22px minmax(0,1fr) 22px 34px;gap:4px;min-height:27px;align-items:center}
.sl i{font:700 11px var(--m);text-transform:uppercase}.sl b{text-align:right}.sl.first-tone{border-top:3px dashed #0003;margin-top:5px;padding-top:5px}
.sl input{appearance:none;width:100%;min-width:0;margin:0;height:22px;touch-action:pan-y;cursor:ew-resize;background:linear-gradient(var(--ink),var(--ink)) 50% 50%/2px 16px no-repeat,linear-gradient(90deg,var(--ends)) 0 50%/100% 8px no-repeat}
.sl input::-webkit-slider-thumb{appearance:none;width:12px;height:20px;background:var(--yel);border:3px solid var(--ink)}
.sl input::-moz-range-thumb{width:6px;height:14px;border-radius:0;background:var(--yel);border:3px solid var(--ink)}
#keys .sl button,#ed-keys .sl button{min-height:24px;height:24px;padding:0;border:0;box-shadow:none;background:none;translate:none;font:900 18px/1 var(--m)}@media (hover:hover){#keys .sl button:hover:enabled,#ed-keys .sl button:hover:enabled{background:var(--yel)}}
.sl input:disabled{opacity:.4;cursor:default}
.sl-copy{width:100%;margin-top:8px}
@media (hover:none),(max-width:700px){.sl{min-height:34px;grid-template-columns:78px 34px minmax(0,1fr) 34px 34px}.sl input{height:34px}#keys .sl button,#ed-keys .sl button{min-height:34px;height:34px;text-align:left}#keys .sl i+button,#ed-keys .sl i+button{text-align:right}}`;
const filmIsBlackAndWhite = (emulsionId) => (ems.find((e) => e.id === emulsionId) || {}).mode === "bw";
const signed = (value) => (value > 0 ? "+" : "") + value;
const sliderSaid = (list, at, value) => PRINT_SLIDERS.find((s) => s.list === list && s.at === at).name.toLowerCase() + " to " + value;
const STEP_OF_KEY = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1 };
let sliderForUpAndDownOrNull = null;
const sliderForUpAndDownLetGo = () => (sliderForUpAndDownOrNull = null);
addEventListener("keydown", (e) => {
  const step = /^Arrow(Up|Down)$/.test(e.key) && STEP_OF_KEY[e.key],
    slider = sliderForUpAndDownOrNull;
  if (!step || !slider || e.ctrlKey || e.metaKey || e.altKey || document.querySelector("dialog[open]")) return;
  if (/INPUT|SELECT|TEXTAREA/.test(e.target.tagName) || !slider.row.offsetParent || slider.row.querySelector("input").disabled) return;
  e.preventDefault();
  asActor("key", () => slider.stepBy(step));
});
addEventListener("pointerdown", (e) => {
  if (!e.target.closest(".sl")) sliderForUpAndDownLetGo();
}, true);
const sliderRowOf = (box, slider) => box.querySelector('[data-slider="' + slider.list + slider.at + '"]');

const COPY_SAID = "copies C, M, Y, D, Blacks, Shadows, Highlights and Whites to every frame that still has them all at 0";
const countedFrames = (count) => count + (count === 1 ? " frame" : " frames");
const copiedSaid = (count, left) =>
  "colour and tone copied to " + countedFrames(count) + (left ? "; " + countedFrames(left) + " left with their own" : "");
let copyPlanLastAsked = { facts: "", plan: null };
async function copyPlanUntilFactsHold(factsNow) {
  for (;;) {
    const facts = JSON.stringify(factsNow());
    if (copyPlanLastAsked.facts !== facts) copyPlanLastAsked = { facts, plan: ft("printRules", "copy", facts) };
    const asked = copyPlanLastAsked;
    try {
      const plan = await asked.plan;
      if (JSON.stringify(factsNow()) === facts) return plan;
    } catch (e) {
      if (copyPlanLastAsked === asked) copyPlanLastAsked = { facts: "", plan: null };
      throw e;
    }
  }
}
async function copyButtonShow(box, factsNow, isOff = () => false) {
  const why = await copyPlanUntilFactsHold(factsNow).then((plan) => plan.why, (e) => textForUser(e, "this copy could not be prepared: reload the page")),
    button = box.querySelector(".sl-copy");
  if (!button) return;
  button.disabled = isOff() || !!why;
  button.title = why || COPY_SAID;
}
function copyButtonBuilt(onCopy) {
  const button = document.createElement("button");
  button.className = "sl-copy";
  button.textContent = "Copy to other frames";
  button.disabled = true;
  button.onclick = onCopy;
  return button;
}

function printSlidersBuild(box, onMove, onCopy) {
  if (!$("sl-css")) document.head.append(Object.assign(document.createElement("style"), { id: "sl-css", textContent: PRINT_SLIDER_CSS }));
  box.replaceChildren(...PRINT_SLIDERS.map((slider) => {
    const row = document.createElement("div");
    row.className = "sl";
    row.dataset.slider = slider.list + slider.at;
    row.classList.toggle("first-tone", slider.list === "tone" && slider.at === 0);
    row.innerHTML = "<i>" + slider.name + '</i><button aria-label="' + slider.name + ' down">−</button><input type="range" min="-' + slider.end + '" max="' + slider.end +
      '" step="1" value="0" aria-label="' + slider.name + '" style="--ends:' + slider.ends + '"><button aria-label="' + slider.name + ' up">+</button><b>0</b>';
    const input = row.querySelector("input"),
      [down, up] = row.querySelectorAll("button");
    let dragOrNull = null,
      isKeyDown = false;
    const letGo = () => {
      if (!dragOrNull) return;
      dragOver(dragOrNull);
      dragOrNull = null;
      sliderForUpAndDownOrNull = { row, stepBy };
      input.blur();
    };
    const moveTo = (value, dragOfTheMove) => {
      row.dataset.value = value;
      row.querySelector("b").textContent = signed(value);
      onMove(slider.list, slider.at, value, dragOfTheMove);
    };
    const move = (dragOfTheMove) => moveTo(+input.value, dragOfTheMove);
    const stepBy = (step) => {
      const value = +row.dataset.value + step,
        isPastTheTone = slider.list === "tone" && Math.abs(value) > TONE_END;
      if (isPastTheTone) return;
      input.value = value;
      moveTo(value, null);
    };
    const press = (step) => {
      sliderForUpAndDownOrNull = { row, stepBy };
      stepBy(step);
    };
    down.onclick = () => press(-1);
    up.onclick = () => press(1);
    input.onpointerdown = () => {
      dragsOver();
      dragOrNull = dragBegun();
    };
    input.onpointerup = input.onpointercancel = input.onchange = letGo;
    input.onkeydown = (e) => {
      const step = STEP_OF_KEY[e.key];
      isKeyDown = !step && KEYS_THAT_MOVE_A_SLIDER.test(e.key);
      if (!step) return;
      e.preventDefault();
      asActor("key", () => stepBy(step));
    };
    input.onkeyup = input.onblur = () => (isKeyDown = false);
    input.oninput = () => {
      if (isKeyDown) asActor("key", () => move(null));
      else if (dragOrNull) asActor("pointer", () => move(dragOrNull));
      else move(null);
    };
    input.ondblclick = () => {
      input.value = 0;
      asActor("pointer", () => move(null));
    };
    return row;
  }), copyButtonBuilt(onCopy));
}
function printSlidersShow(box, values, { isBlackAndWhite, isDisabled }, onMove, onCopy) {
  if (!box.firstElementChild) printSlidersBuild(box, onMove, onCopy);
  if (isDisabled) dragsOver();
  for (const slider of PRINT_SLIDERS) {
    const row = sliderRowOf(box, slider),
      input = row.querySelector("input"),
      value = values[slider.list][slider.at];
    row.hidden = !!slider.isColourOnly && isBlackAndWhite;
    row.style.display = row.hidden ? "none" : "";
    for (const control of row.querySelectorAll("input,button")) control.disabled = !!isDisabled;
    row.dataset.value = value;
    if (+input.value !== value) input.value = value;
    row.querySelector("b").textContent = signed(value);
    row.title = [slider.says, slider.key && "keys " + keyFor(slider.key + "-") + " and " + keyFor(slider.key + "+"),
                 "double-click: 0"].filter(Boolean).join(" · ");
  }
}
