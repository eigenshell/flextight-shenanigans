// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const PRINT_SLIDERS = [
  { list: "cmyd", at: 0, name: "Cyan", ends: "#e2453c,#cfc8b8,#19b5d8", isColourOnly: true, key: "c" },
  { list: "cmyd", at: 1, name: "Magenta", ends: "#2fa84f,#cfc8b8,#d63fa5", isColourOnly: true, key: "m" },
  { list: "cmyd", at: 2, name: "Yellow", ends: "#3a5be0,#cfc8b8,#f2cf1d", isColourOnly: true, key: "y" },
  { list: "cmyd", at: 3, name: "Density", ends: "#fff,#cfc8b8,#111", key: "d", says: "the whole print lighter or darker" },
  { list: "tone", at: 0, name: "Blacks", ends: "#000,#777", says: "how dark the deepest black is" },
  { list: "tone", at: 1, name: "Shadows", ends: "#222,#999", says: "the dark tones; the deepest black stays" },
  { list: "tone", at: 2, name: "Highlights", ends: "#777,#ddd", says: "the bright tones; the brightest white stays" },
  { list: "tone", at: 3, name: "Whites", ends: "#aaa,#fff", says: "how bright the brightest white is" },
];
const PRINT_SLIDER_END = { cmyd: 30, tone: 100 };
const KEYS_THAT_MOVE_A_SLIDER = /^(Arrow(Left|Right|Up|Down)|Page(Up|Down)|Home|End)$/;
const PRINT_SLIDER_CSS = `.sl{display:grid;grid-template-columns:88px minmax(0,1fr) 38px;gap:8px;min-height:27px;align-items:center}
.sl i{font:700 11px var(--m);text-transform:uppercase}.sl b{text-align:right}.sl.first-tone{border-top:3px dashed #0003;margin-top:5px;padding-top:5px}
.sl input{appearance:none;width:100%;min-width:0;margin:0;height:22px;touch-action:pan-y;cursor:ew-resize;background:linear-gradient(var(--ink),var(--ink)) 50% 50%/2px 16px no-repeat,linear-gradient(90deg,var(--ends)) 0 50%/100% 8px no-repeat}
.sl input::-webkit-slider-thumb{appearance:none;width:12px;height:20px;background:var(--yel);border:3px solid var(--ink)}
.sl input::-moz-range-thumb{width:6px;height:14px;border-radius:0;background:var(--yel);border:3px solid var(--ink)}
.sl input:disabled{opacity:.4;cursor:default}
@media (hover:none){.sl{min-height:40px}.sl input{height:36px}}`;
const filmIsBlackAndWhite = (emulsionId) => (ems.find((e) => e.id === emulsionId) || {}).mode === "bw";
const signed = (value) => (value > 0 ? "+" : "") + value;
const sliderSaid = (list, at, value) => PRINT_SLIDERS.find((s) => s.list === list && s.at === at).name.toLowerCase() + " to " + value;
const sliderRowOf = (box, slider) => box.querySelector('[data-slider="' + slider.list + slider.at + '"]');

function printSlidersBuild(box, onMove) {
  if (!$("sl-css")) document.head.append(Object.assign(document.createElement("style"), { id: "sl-css", textContent: PRINT_SLIDER_CSS }));
  box.replaceChildren(...PRINT_SLIDERS.map((slider) => {
    const row = document.createElement("div"),
      end = PRINT_SLIDER_END[slider.list];
    row.className = "sl";
    row.dataset.slider = slider.list + slider.at;
    row.classList.toggle("first-tone", slider.list === "tone" && slider.at === 0);
    row.innerHTML = "<i>" + slider.name + '</i><input type="range" min="-' + end + '" max="' + end +
      '" step="1" value="0" aria-label="' + slider.name + '" style="--ends:' + slider.ends + '"><b>0</b>';
    const input = row.querySelector("input");
    let dragOrNull = null,
      isKeyDown = false;
    const letGo = () => {
      if (!dragOrNull) return;
      dragOver(dragOrNull);
      dragOrNull = null;
      input.blur();
    };
    const move = (dragOfTheMove) => {
      row.querySelector("b").textContent = signed(+input.value);
      onMove(slider.list, slider.at, +input.value, dragOfTheMove);
    };
    input.onpointerdown = () => {
      dragsOver();
      dragOrNull = dragBegun();
    };
    input.onpointerup = input.onpointercancel = input.onchange = letGo;
    input.onkeydown = (e) => (isKeyDown = KEYS_THAT_MOVE_A_SLIDER.test(e.key));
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
  }));
}
function printSlidersShow(box, values, { isBlackAndWhite, isDisabled }, onMove) {
  if (!box.firstElementChild) printSlidersBuild(box, onMove);
  if (isDisabled) dragsOver();
  for (const slider of PRINT_SLIDERS) {
    const row = sliderRowOf(box, slider),
      input = row.querySelector("input"),
      value = values[slider.list][slider.at];
    row.hidden = !!slider.isColourOnly && isBlackAndWhite;
    row.style.display = row.hidden ? "none" : "";
    input.disabled = !!isDisabled;
    if (+input.value !== value) input.value = value;
    row.querySelector("b").textContent = signed(value);
    row.title = [slider.says, slider.key && "keys " + keyFor(slider.key + "-") + " and " + keyFor(slider.key + "+"),
                 "double-click: 0"].filter(Boolean).join(" · ");
  }
}
