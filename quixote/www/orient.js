// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const ORIENT_MODEL = "orient.bin";

let orientNetPromiseOrNull = null;
function orientReady() {
  if (!orientNetPromiseOrNull) orientNetPromiseOrNull = orientOpen().catch(() => false);
  return orientNetPromiseOrNull;
}
const ORIENT_GPU_STOPPED = null;
async function orientOpen() {
  const adapter = await ft("orientGpu").catch(() => ORIENT_GPU_STOPPED);
  if (adapter === ORIENT_GPU_STOPPED) {
    orientNetPromiseOrNull = null;
    return false;
  }
  if (!adapter) return false;
  const r = await fetch(ORIENT_MODEL);
  if (!r.ok) return false;
  await ft("orientOpen", new Uint8Array(await r.arrayBuffer()));
  return true;
}
async function orientNewPreviewFrames(numbers) {
  if (!numbers.length || !(await orientReady())) return [];
  const r = await ft("orientPreview", numbers).catch(() => null);
  return r ? r.frames.filter((f) => f.rotate) : [];
}
