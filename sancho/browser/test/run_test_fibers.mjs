// SPDX-License-Identifier: GPL-2.0-or-later
import { readFile } from "node:fs/promises";
import { create_fiber_scheduler } from "../www/sc_fiber_scheduler.js";
import { create_wasi } from "../www/wasi_memory.js";

const TEST_TIMEOUT_MS = 20000;
const POLL_MS = 5;

const wasm_path = process.argv[2];
const compiled = await WebAssembly.compile(await readFile(wasm_path));
let failures = 0;

const report = (is_true, what) => {
  if (!is_true) failures++;
  console.log(`${is_true ? "ok" : "not ok"} ${what}`);
};

const pause = (duration_ms) => new Promise((resolve) => setTimeout(resolve, duration_ms));

async function start_instance(name) {
  const lines = [];
  const errors = [];
  const wasi = create_wasi({
    args: ["test_fibers"],
    on_output: (stream, line) => {
      lines.push(line);
      console.log(`${name} ${stream}: ${line}`);
    },
  });
  const scheduler = create_fiber_scheduler({ on_error: (error) => errors.push(error) });
  const instance = await WebAssembly.instantiate(compiled, { ...wasi.imports, ...scheduler.imports });
  wasi.initialize(instance);
  scheduler.attach(instance);
  return { exports: instance.exports, scheduler, lines, errors };
}

async function wait_for(condition) {
  const deadline_ms = performance.now() + TEST_TIMEOUT_MS;
  while (!condition()) {
    if (performance.now() > deadline_ms) return false;
    await pause(POLL_MS);
  }
  return true;
}

async function test_locks_waits_and_joins() {
  const { exports, scheduler, lines, errors } = await start_instance("fibers");
  report(exports.test_fibers_start() === 0, "the main fiber is fiber 0");
  report(scheduler.fiber_count() === 1, "starting a fiber does not run it inline");
  const are_both_waiting = await wait_for(() => exports.test_fibers_host_waiters() === 2 || errors.length > 0);
  report(are_both_waiting && errors.length === 0, "both fibers wait for the host");
  const states = scheduler.fiber_states();
  report(states.length === 3 && states.every((fiber) => fiber.is_started && !fiber.is_woken),
    "all three fibers are suspended while the host calls in");
  report(exports.test_fibers_poke() === -1, "a host call runs outside any fiber while the fibers sleep");
  const is_finished = await wait_for(() => scheduler.fiber_count() === 0 || errors.length > 0);
  report(is_finished && errors.length === 0, "every fiber finished");
  for (const error of errors) console.log(`fibers error: ${error.stack}`);
  report(exports.test_fibers_result() === 0, "the C checks passed");
  report(lines.filter((line) => line.startsWith("not ok")).length === 0, "no C check failed");
  report(lines.some((line) => line.startsWith("done:")), "the main fiber ran to its end");
}

async function test_taking_a_held_lock_outside_any_fiber_fails_loudly() {
  const { exports, scheduler, lines, errors } = await start_instance("outside");
  report(exports.test_fibers_hold_scanner() === 0, "a fiber starts to hold the scanner lock");
  const is_suspended = await wait_for(() => {
    const [fiber] = scheduler.fiber_states();
    return fiber !== undefined && fiber.is_started;
  });
  report(is_suspended && errors.length === 0, "the holder suspends with the lock held");
  let thrown = null;
  try {
    exports.test_fibers_take_scanner_outside();
  } catch (error) {
    thrown = error;
  }
  report(thrown instanceof WebAssembly.RuntimeError, "taking it outside any fiber traps");
  report(lines.some((line) => line.includes("scanner taken outside any fiber")), "and says why in the log");
}

const watchdog = setTimeout(() => {
  console.log("not ok the test ran out of time");
  process.exit(1);
}, TEST_TIMEOUT_MS * 2);

await test_locks_waits_and_joins();
await test_taking_a_held_lock_outside_any_fiber_fails_loudly();
clearTimeout(watchdog);
console.log(failures === 0 ? "test_fibers: ok" : `test_fibers: ${failures} failed`);
process.exitCode = failures === 0 ? 0 : 1;
