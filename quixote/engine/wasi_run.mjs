// SPDX-License-Identifier: GPL-2.0-or-later
import { readFile } from 'node:fs/promises';
import { WASI } from 'node:wasi';

const [wasmPath, directoryOpenedAtItsOwnPath, ...args] = process.argv.slice(2);
const wasi = new WASI({
    version: 'preview1',
    args: ['ftdev', ...args],
    env: {},
    preopens: { [directoryOpenedAtItsOwnPath]: directoryOpenedAtItsOwnPath },
    returnOnExit: true,
});
const mod = await WebAssembly.compile(await readFile(wasmPath));
const inst = await WebAssembly.instantiate(mod, wasi.getImportObject());
process.exitCode = wasi.start(inst);
