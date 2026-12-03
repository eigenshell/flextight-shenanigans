// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const toggleOn = (button) => button.getAttribute("aria-pressed") === "true";
function toggleSet(button, on) {
  button.setAttribute("aria-pressed", on ? "true" : "false");
}
function toggleWire(button, onFlip) {
  button.onclick = () => {
    toggleSet(button, !toggleOn(button));
    onFlip(toggleOn(button));
  };
}
