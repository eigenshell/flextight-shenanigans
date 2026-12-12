// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const DUST_MODEL = "dust.bin";

let dustNetPromiseOrNull = null,
  dustGpuAdapterName = "";
function dustReady() {
  if (!dustNetPromiseOrNull)
    dustNetPromiseOrNull = dustOpen().catch((e) => {
      dustNetPromiseOrNull = null;
      throw e;
    });
  return dustNetPromiseOrNull;
}
async function dustOpen() {
  if (new Uint8Array(new Uint16Array([1]).buffer)[0] !== 1) {
    logSay("dust", "host is big-endian: 16-bit little-endian samples required");
    throw new Error("dust removal does not run on this computer");
  }
  dustGpuAdapterName = await ft("dustGpu");
  logSay("dust", "webgpu adapter: " + (dustGpuAdapterName || "unnamed"));
  const r = await fetch(DUST_MODEL);
  if (!r.ok) {
    logSay("dust", "GET " + DUST_MODEL + ": " + r.status + " " + r.statusText);
    throw new Error("dust removal could not load: reload the page");
  }
  const model = new Uint8Array(await r.arrayBuffer());
  await ft("dustOpen", model);
  logSay("dust", DUST_MODEL + ": " + model.length + " bytes loaded");
}

async function dustCleaner(columns, rows, ppi) {
  await ft("dustBegin", columns, rows, ppi, true);
  await dustReady();
  const handle = await ft("dustBegin", columns, rows, ppi, false),
    startedAt = performance.now();
  logSay("dust", "begin " + columns + "x" + rows + " at " + ppi + " ppi on " + (dustGpuAdapterName || "unnamed adapter"));
  let isOpen = true;
  const close = () => {
    isOpen = false;
    logSay("dust", "end " + columns + "x" + rows + " in " + Math.round(performance.now() - startedAt) + " ms");
    return ft("dustEnd", handle);
  };
  return {
    pushCopyOf: (bytes) =>
      isOpen ? ft("dustRows", handle, bytes) : Promise.reject(new Error("dust removal stopped")),
    end: () => (isOpen ? close() : Promise.resolve()),
    free: () => (isOpen ? close().catch(() => null) : Promise.resolve()),
  };
}
