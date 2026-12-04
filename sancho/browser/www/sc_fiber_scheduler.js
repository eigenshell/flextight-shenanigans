// SPDX-License-Identifier: GPL-2.0-or-later
const ASYNCIFY_NORMAL = 0;
const ASYNCIFY_UNWINDING = 1;
const ASYNCIFY_REWINDING = 2;
const UNTIL_WOKEN = 0xffffffff;
const SLICE_MS = 20;

export function create_fiber_scheduler({ on_error = (error) => { throw error; } } = {}) {
  const fibers = new Map();
  let exports = null;
  let running_fiber = -1;
  let is_running = false;
  let is_broken = false;
  let timer = null;
  let timer_due_ms = Infinity;

  const read_now_ms = () => Math.floor(performance.now()) >>> 0;
  const is_deadline_passed = (deadline_ms, now_ms) =>
    deadline_ms !== UNTIL_WOKEN && ((now_ms - deadline_ms) | 0) >= 0;
  const is_runnable = (fiber, now_ms) =>
    fiber.is_started === false || fiber.is_woken || is_deadline_passed(fiber.deadline_ms, now_ms);

  const run_in_ms = (delay_ms) => {
    if (is_broken || is_running) return;
    const due_ms = performance.now() + delay_ms;
    if (timer !== null && timer_due_ms <= due_ms) return;
    if (timer !== null) clearTimeout(timer);
    timer_due_ms = due_ms;
    timer = setTimeout(run, delay_ms);
  };

  const enter = (id, fiber) => {
    running_fiber = id;
    fiber.is_woken = false;
    if (fiber.is_started) exports.asyncify_start_rewind(fiber.asyncify_data_address);
    fiber.is_started = true;
    try {
      exports.sc_fiber_enter(id);
    } finally {
      running_fiber = -1;
    }
    if (exports.asyncify_get_state() === ASYNCIFY_UNWINDING) exports.asyncify_stop_unwind();
    else fibers.delete(id);
  };

  const run_runnable_fibers_once = () => {
    let entered_count = 0;
    for (const [id, fiber] of [...fibers]) {
      if (fibers.get(id) !== fiber || is_runnable(fiber, read_now_ms()) === false) continue;
      enter(id, fiber);
      entered_count++;
    }
    return entered_count;
  };

  const find_sleep_ms = () => {
    const now_ms = read_now_ms();
    let sleep_ms = Infinity;
    for (const fiber of fibers.values()) {
      if (fiber.deadline_ms === UNTIL_WOKEN) continue;
      sleep_ms = Math.min(sleep_ms, Math.max(0, (fiber.deadline_ms - now_ms) | 0));
    }
    return sleep_ms;
  };

  function run() {
    timer = null;
    timer_due_ms = Infinity;
    if (is_broken) return;
    const slice_end_ms = performance.now() + SLICE_MS;
    is_running = true;
    try {
      while (run_runnable_fibers_once() > 0) {
        if (performance.now() >= slice_end_ms) break;
      }
    } catch (error) {
      is_broken = true;
      on_error(error);
      return;
    } finally {
      is_running = false;
    }
    const sleep_ms = performance.now() >= slice_end_ms ? 0 : find_sleep_ms();
    if (sleep_ms !== Infinity) run_in_ms(sleep_ms);
  }

  const mark_all_woken = () => {
    for (const [id, fiber] of fibers) {
      if (id !== running_fiber) fiber.is_woken = true;
    }
    run_in_ms(0);
  };

  const suspend = (deadline_ms) => {
    if (exports.asyncify_get_state() === ASYNCIFY_REWINDING) {
      exports.asyncify_stop_rewind();
      return;
    }
    const fiber = fibers.get(running_fiber);
    if (fiber === undefined) throw new Error("sc_fiber: suspend outside a fiber entered by the scheduler");
    fiber.deadline_ms = deadline_ms >>> 0;
    exports.asyncify_start_unwind(fiber.asyncify_data_address);
  };

  const started = (id, asyncify_data_address) => {
    fibers.set(id, { asyncify_data_address, deadline_ms: UNTIL_WOKEN, is_woken: false, is_started: false });
    run_in_ms(0);
  };

  return {
    imports: { sc_fiber: { suspend, wake_all: mark_all_woken, now_ms: read_now_ms, started } },
    attach(instance) {
      exports = instance.exports;
      if (exports.asyncify_get_state() !== ASYNCIFY_NORMAL) throw new Error("sc_fiber: module is not idle");
    },
    wake_all: mark_all_woken,
    now_ms: read_now_ms,
    fiber_count: () => fibers.size,
    is_broken: () => is_broken,
    fiber_states: () => [...fibers].map(([id, fiber]) => ({ id, ...fiber })),
  };
}
