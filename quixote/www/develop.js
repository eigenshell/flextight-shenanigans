// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const WEBGPU_HOWTO_URL = "https://github.com/eigenshell/flextight-shenanigans/blob/main/docs/webgpu.md";
let canDevelop = null;
let developAsking = null;

function developAsk() {
  if (!developAsking) {
    developAsking = ft("gpuState").then(
      (state) => {
        canDevelop = state.canDevelop;
        return canDevelop;
      },
      () => {
        canDevelop = false;
        return false;
      });
  }
  return developAsking;
}
