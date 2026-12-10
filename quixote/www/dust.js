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
  if (new Uint8Array(new Uint16Array([1]).buffer)[0] !== 1)
    throw new Error("dust removal reads 16-bit samples little-endian: this machine is not");
  dustGpuAdapterName = await ft("dustGpu");
  const r = await fetch(DUST_MODEL);
  if (!r.ok) throw new Error(DUST_MODEL + " (the dust network): " + r.status + " " + r.statusText);
  await ft("dustOpen", new Uint8Array(await r.arrayBuffer()));
}

async function dustCleaner(columns, rows, ppi) {
  await ft("dustBegin", columns, rows, ppi, true);
  await dustReady();
  const handle = await ft("dustBegin", columns, rows, ppi, false);
  let isOpen = true;
  const close = () => {
    isOpen = false;
    return ft("dustEnd", handle);
  };
  return {
    pushCopyOf: (bytes) =>
      isOpen ? ft("dustRows", handle, bytes) : Promise.reject(new Error("dust removal: this frame's cleaner is closed")),
    end: () => (isOpen ? close() : Promise.resolve()),
    free: () => (isOpen ? close().catch(() => null) : Promise.resolve()),
  };
}
