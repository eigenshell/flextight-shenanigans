# SPDX-License-Identifier: GPL-2.0-or-later
import bisect
import collections
import os
import struct
import subprocess
import sys
import time
from pathlib import Path

RECORD_WALL_MS_THEN_PAGE_MS = struct.Struct("=QQ")
SAMPLED_EVERY_S = 0.05
SAMPLES_A_WAIT_CAN_SPAN = 600
ONE_ADVANCE_AT_MOST_NS = 250 * 10**6
ASKED_AGAIN_AFTER_S = 0.02
PROC_FILE_BYTES_AT_MOST = 65536


ThreadCounters = collections.namedtuple(
    "ThreadCounters", "ran_ns waited_for_a_core_ns is_runnable")
NEVER_SEEN = ThreadCounters(0, 0, False)


def words_or_empty_once_gone(path):
    try:
        file = os.open(path, os.O_RDONLY)
    except OSError:
        return []
    try:
        return os.read(file, PROC_FILE_BYTES_AT_MOST).split()
    except OSError:
        return []
    finally:
        os.close(file)


def threads_of(pid, proc):
    try:
        return ["%s/%d/task/%s" % (proc, pid, thread)
                for thread in os.listdir("%s/%d/task" % (proc, pid))]
    except OSError:
        return []


def is_runnable(thread):
    after_its_name_which_may_hold_spaces = b" ".join(
        words_or_empty_once_gone(thread + "/stat")).rpartition(b") ")[2]
    return after_its_name_which_may_hold_spaces.startswith(b"R")


def counters_by_thread_of(root_pid, proc="/proc"):
    by_thread, pids = {}, [root_pid]
    while pids:
        for thread in threads_of(pids.pop(), proc):
            pids += [int(pid) for pid in
                     words_or_empty_once_gone(thread + "/children")
                     if int(pid) != os.getpid()]
            counters = words_or_empty_once_gone(thread + "/schedstat")
            if len(counters) >= 2:
                by_thread[thread] = ThreadCounters(
                    int(counters[0]), int(counters[1]), is_runnable(thread))
    return by_thread


class Sample:

    def __init__(self, wall_ns, runnable_at_its_end):
        self.wall_ns, self.ran_ns, self.waited_ns = wall_ns, 0, 0
        self.runnable_at_its_end = runnable_at_its_end

    def page_ns(self):
        return self.wall_ns * (1 - self.waited_ns / max(
            self.wall_ns, self.ran_ns + self.waited_ns))


class PageTime:

    def __init__(self, counters_by_thread):
        self.ns = self.of_older_samples_ns = 0
        self.seen_by_thread = dict(counters_by_thread)
        self.newest_first = collections.deque()

    def pass_by(self, wall_ns, counters_by_thread):
        self.newest_first.appendleft(Sample(wall_ns, {
            thread for thread, counters in counters_by_thread.items()
            if counters.is_runnable}))
        for thread, counters in counters_by_thread.items():
            before = self.seen_by_thread.get(thread, NEVER_SEEN)
            self.newest_first[0].ran_ns += max(
                0, counters.ran_ns - before.ran_ns)
            self.spread_a_wait_told_at_its_end(
                thread, counters.waited_for_a_core_ns -
                before.waited_for_a_core_ns)
        self.seen_by_thread.update(counters_by_thread)
        while len(self.newest_first) > SAMPLES_A_WAIT_CAN_SPAN:
            self.of_older_samples_ns += self.newest_first.pop().page_ns()
        self.ns = max(self.ns, self.of_older_samples_ns + sum(
            sample.page_ns() for sample in self.newest_first))

    def spread_a_wait_told_at_its_end(self, thread, waited_ns):
        for sample in self.newest_first:
            is_a_sleep_the_kernel_told_as_a_wait = \
                sample is not self.newest_first[0] and \
                thread not in sample.runnable_at_its_end
            if waited_ns <= 0 or is_a_sleep_the_kernel_told_as_a_wait:
                return
            sample.waited_ns += min(waited_ns, sample.wall_ns)
            waited_ns -= sample.wall_ns


def sample_while_the_parent_lives(path, root_pid):
    parent, at_ns = os.getppid(), time.monotonic_ns()
    page = PageTime(counters_by_thread_of(root_pid))
    with open(path, "ab", buffering=0) as out:
        while os.getppid() == parent:
            record = RECORD_WALL_MS_THEN_PAGE_MS.pack(
                time.time_ns() // 10**6, int(page.ns) // 10**6)
            if out.write(record) != len(record):
                sys.exit("the page clock was cut short: is the disk full?")
            time.sleep(SAMPLED_EVERY_S)
            now_ns = time.monotonic_ns()
            page.pass_by(min(now_ns - at_ns, ONE_ADVANCE_AT_MOST_NS),
                         counters_by_thread_of(root_pid))
            at_ns = now_ns


class PageClock:

    def __init__(self, path, root_pid=None):
        self.path = Path(path)
        self.sampler = subprocess.Popen(
            [sys.executable, __file__, str(path),
             str(root_pid or os.getpid())])
        while not self.path.exists() or not self.path.stat().st_size:
            self.check_it_runs()
            time.sleep(ASKED_AGAIN_AFTER_S)

    def check_it_runs(self):
        if self.sampler.poll() is not None:
            raise RuntimeError("the page clock stopped")

    def now_s(self):
        self.check_it_runs()
        with open(self.path, "rb") as f:
            f.seek(-RECORD_WALL_MS_THEN_PAGE_MS.size, os.SEEK_END)
            _, page_ms = RECORD_WALL_MS_THEN_PAGE_MS.unpack(
                f.read(RECORD_WALL_MS_THEN_PAGE_MS.size))
        return page_ms / 1000

    def at_s(self, wall_s):
        records = list(RECORD_WALL_MS_THEN_PAGE_MS.iter_unpack(
            self.path.read_bytes()))
        after = bisect.bisect_left(records, (wall_s * 1000, 0))
        if after == 0 or after == len(records):
            return records[min(after, len(records) - 1)][1] / 1000
        (wall0, page0), (wall1, page1) = records[after - 1:after + 1]
        part = (wall_s * 1000 - wall0) / (wall1 - wall0)
        return (page0 + part * (page1 - page0)) / 1000

    def sleep(self, seconds):
        until_s = self.now_s() + seconds
        while self.now_s() < until_s:
            time.sleep(ASKED_AGAIN_AFTER_S)

    def close(self):
        self.sampler.kill()
        self.sampler.wait()


if __name__ == "__main__":
    sample_while_the_parent_lives(sys.argv[1], int(sys.argv[2]))
