# SPDX-License-Identifier: GPL-2.0-or-later
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

import pytest

from tests.page_clock import (ONE_ADVANCE_AT_MOST_NS, RECORD_WALL_MS_THEN_PAGE_MS,
                              PageClock, PageTime, ThreadCounters,
                              counters_by_thread_of)

MS = 10**6
THIS_THREAD = Path("/proc/%d/task/%d" % (os.getpid(), os.getpid()))
HAS_COUNTERS = (THIS_THREAD / "schedstat").exists() and \
    (THIS_THREAD / "children").exists()
needs_counters = pytest.mark.skipif(
    not HAS_COUNTERS, reason="needs schedstat and children under "
    "/proc/PID/task/TID, from the kernel")
LOOKED_AT_FOR_S = 2
SAYS_IT_RUNS = "print(1, flush=True); "
BUSY = SAYS_IT_RUNS + "\nwhile True: pass"
IDLE = "import time; " + SAYS_IT_RUNS + "time.sleep(600)"


def page_ms_after(samples, runnable=()):
    page, shown, counters = PageTime({}), [], {}
    for wall_ms, by_thread in samples:
        for thread, (ran_ms, waited_ms) in by_thread.items():
            ran, waited, _ = counters.get(thread, (0, 0, False))
            counters[thread] = ThreadCounters(
                ran + ran_ms * MS, waited + waited_ms * MS,
                thread in runnable)
        page.pass_by(wall_ms * MS, {n: counters[n] for n in by_thread})
        shown.append(page.ns / MS)
    return shown


def test_time_waiting_for_a_core_is_not_page_time():
    assert page_ms_after([(50, {"1": (20, 30)})]) == [pytest.approx(20)]


def test_a_page_that_neither_runs_nor_waits_ages_as_the_wall():
    assert page_ms_after([(50, {"1": (0, 0)})] * 2) == [50, 100]


def test_threads_waiting_side_by_side_slow_the_clock_and_never_stop_it():
    eight = {str(n): (10, 30) for n in range(8)}
    assert page_ms_after([(50, eight)]) == [pytest.approx(50 / 4)]


def test_a_wait_told_only_at_its_end_is_taken_off_once_and_never_goes_back():
    untold, told, running = {"1": (0, 0)}, {"1": (0, 500)}, {"1": (50, 0)}
    shown = page_ms_after([(50, untold)] * 9 + [(50, told)] +
                          [(50, running)] * 20, runnable={"1"})
    assert shown == sorted(shown)
    assert shown[8] == shown[9] == 450
    assert shown[-1] == pytest.approx(20 * 50)


def test_long_waits_side_by_side_are_taken_off_as_one():
    untold = {str(n): (0, 0) for n in range(6)}
    told = {thread: (0, 500) for thread in untold}
    shown = page_ms_after(
        [(50, untold)] * 9 + [(50, told)] + [(50, untold)] * 20,
        runnable=untold)
    assert shown[-1] == pytest.approx(20 * 50)


def test_a_sleep_the_kernel_tells_as_a_wait_slows_one_sample_at_most():
    asleep, told = {"1": (0, 0)}, {"1": (0, 500)}
    shown = page_ms_after([(50, asleep)] * 9 + [(50, told)] +
                          [(50, asleep)] * 20)
    assert shown[-1] == 29 * 50


def test_a_thread_the_kernel_left_out_once_is_not_counted_from_zero_again():
    waited, idle = {"1": (0, 50)}, {"1": (0, 0)}
    shown = page_ms_after([(50, waited)] * 10 + [(50, {}), (50, idle)])
    assert shown[-1] == 100


def test_without_the_kernels_counters_page_time_is_wall_time(tmp_path):
    none = counters_by_thread_of(os.getpid(), tmp_path)
    assert none == {}
    assert page_ms_after([(50, none)] * 3)[-1] == 150


def on_the_first_core():
    os.sched_setaffinity(0, {min(os.sched_getaffinity(0))})


class OnOneCore:

    def __init__(self, *scripts):
        shell = "".join('"%s" -c "%s" & ' % (sys.executable, script)
                        for script in scripts) + "wait"
        self.shell = subprocess.Popen(
            ["sh", "-c", shell], start_new_session=True,
            stdout=subprocess.PIPE, preexec_fn=on_the_first_core)
        for _ in scripts:
            assert self.shell.stdout.readline() == b"1\n"

    def __enter__(self):
        return self.shell.pid

    def __exit__(self, *exception):
        os.killpg(self.shell.pid, signal.SIGKILL)
        self.shell.wait()
        self.shell.stdout.close()


def page_s_per_wall_s(tmp_path, root_pid):
    clock = PageClock(tmp_path / "clock", root_pid)
    try:
        page_s, wall_s = clock.now_s(), time.monotonic()
        time.sleep(LOOKED_AT_FOR_S)
        return (clock.now_s() - page_s) / (time.monotonic() - wall_s)
    finally:
        clock.close()


@needs_counters
def test_six_busy_processes_on_one_core_age_at_a_sixth_of_the_wall(tmp_path):
    with OnOneCore(*[BUSY] * 6) as page:
        assert 0 < page_s_per_wall_s(tmp_path, page) < 1 / 3


@needs_counters
def test_a_held_page_ages_as_the_wall_whatever_runs_outside_the_tests(
        tmp_path):
    with OnOneCore(*[BUSY] * 3), OnOneCore(*[IDLE] * 6) as page:
        assert page_s_per_wall_s(tmp_path, page) > 0.7


@needs_counters
def test_runs_beside_a_held_page_slow_its_clock_so_it_must_run_alone(
        tmp_path):
    with OnOneCore(IDLE, *[BUSY] * 6) as page:
        assert 0 < page_s_per_wall_s(tmp_path, page) < 1 / 3


def test_a_sampler_that_stood_still_never_skips_a_limit_at_once(tmp_path):
    clock = PageClock(tmp_path / "clock")
    try:
        clock.sampler.send_signal(signal.SIGSTOP)
        time.sleep(2)
        clock.sampler.send_signal(signal.SIGCONT)
        time.sleep(0.5)
    finally:
        clock.close()
    page_ms = [page for _, page in RECORD_WALL_MS_THEN_PAGE_MS.iter_unpack(
        clock.path.read_bytes())]
    assert max(b - a for a, b in zip(page_ms, page_ms[1:])) <= \
        ONE_ADVANCE_AT_MOST_NS / MS + 1
