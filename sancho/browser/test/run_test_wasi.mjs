// SPDX-License-Identifier: GPL-2.0-or-later
import { readFile } from "node:fs/promises";
import { create_wasi } from "../www/wasi_memory.js";

const wasm_path = process.argv[2];
const compiled = await WebAssembly.compile(await readFile(wasm_path));
let failures = 0;

const report = (is_true, what) => {
  if (!is_true) failures++;
  console.log(`${is_true ? "ok" : "not ok"} ${what}`);
};

const lines = { stdout: [], stderr: [] };
const wasi = create_wasi({
  args: ["test_wasi", "first"],
  environment: { FTIO_FAKE_DEVS: "micro-scan" },
  on_output: (stream, line) => {
    lines[stream].push(line);
    console.log(`${stream}: ${line}`);
  },
});
wasi.files.write_file("/image/fake.txt", "from the host");
const instance = await WebAssembly.instantiate(compiled, wasi.imports);
const exit_code = wasi.run(instance);

report(exit_code === 0, "the program exits with 0");
report(lines.stdout.some((line) => line === "done: 0 failed"), "every C check passed");
report(lines.stdout.every((line) => !line.startsWith("not ok")), "no C check failed");
report(lines.stderr.includes("a line on stderr"), "stderr arrives line by line");
report(new TextDecoder().decode(wasi.files.read_file("out/result.txt") ?? new Uint8Array()) === "done",
  "the host reads a file the program wrote");
report(JSON.stringify(wasi.files.list("/")) === JSON.stringify(["dev", "image", "out"]), "the root holds what is left");
const exiting = create_wasi({ args: ["test_wasi", "exit"] });
report(exiting.run(await WebAssembly.instantiate(compiled, exiting.imports)) === 7, "exit() ends the run with its code");

console.log(failures === 0 ? "test_wasi: ok" : `test_wasi: ${failures} failed`);
process.exitCode = failures === 0 ? 0 : 1;
