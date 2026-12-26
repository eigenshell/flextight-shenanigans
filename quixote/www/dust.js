// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const DUST_MODEL = "dust.bin";

let dustNetPromiseOrNull = null,
  dustGpuAdapterName = "";
function dustReady(scanIdOrUndefined) {
  if (!dustNetPromiseOrNull)
    dustNetPromiseOrNull = dustOpen(scanIdOrUndefined).catch((e) => {
      dustNetPromiseOrNull = null;
      throw e;
    });
  return dustNetPromiseOrNull;
}
const dustAsking = (scanIdOrUndefined) => (op, ...input) => engineCallIsAbout(scanIdOrUndefined, ft(op, ...input));
async function dustOpen(scanIdOrUndefined) {
  const ask = dustAsking(scanIdOrUndefined);
  if (new Uint8Array(new Uint16Array([1]).buffer)[0] !== 1) {
    logSay("dust", "host is big-endian: 16-bit little-endian samples required", scanIdOrUndefined);
    throw new Error("dust removal does not run on this computer");
  }
  dustGpuAdapterName = await ask("dustGpu");
  logSay("dust", "webgpu adapter: " + (dustGpuAdapterName || "unnamed"), scanIdOrUndefined);
  const r = await fetch(DUST_MODEL);
  if (!r.ok) {
    logSay("dust", "GET " + DUST_MODEL + ": " + r.status + " " + r.statusText, scanIdOrUndefined);
    throw new Error("dust removal could not load: reload the page");
  }
  const model = new Uint8Array(await r.arrayBuffer());
  await ask("dustOpen", model);
  logSay("dust", DUST_MODEL + ": " + model.length + " bytes loaded", scanIdOrUndefined);
}

async function dustCleaner(columns, rows, ppi, scanIdOrUndefined) {
  const ask = dustAsking(scanIdOrUndefined);
  await ask("dustBegin", columns, rows, ppi, true);
  await dustReady(scanIdOrUndefined);
  const handle = await ask("dustBegin", columns, rows, ppi, false),
    startedAt = performance.now();
  logSay("dust", "begin " + columns + "x" + rows + " at " + ppi + " ppi on " + (dustGpuAdapterName || "unnamed adapter"), scanIdOrUndefined);
  let isOpen = true;
  const close = () => {
    isOpen = false;
    logSay("dust", "end " + columns + "x" + rows + " in " + Math.round(performance.now() - startedAt) + " ms", scanIdOrUndefined);
    return ask("dustEnd", handle);
  };
  return {
    pushCopyOf: (bytes) =>
      isOpen ? ask("dustRows", handle, bytes) : Promise.reject(new Error("dust removal stopped")),
    end: () => (isOpen ? close() : Promise.resolve()),
    free: () => (isOpen ? close().catch(() => null) : Promise.resolve()),
  };
}
