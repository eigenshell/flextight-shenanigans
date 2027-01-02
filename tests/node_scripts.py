# SPDX-License-Identifier: GPL-2.0-or-later
import json
import os
import shutil
import subprocess
from pathlib import Path

ONE_NODE_RUNNING_EACH_SCRIPT_IN_A_NEW_SCOPE = \
    Path(__file__).parent / "fixtures" / "node_scripts.js"
OLDEST_NODE_WHOSE_GC_SURVIVES_WASM_MEMORY_GROWTH = 22


def node_whose_gc_survives_wasm_memory_growth():
    for n in (os.environ.get("NODE"), shutil.which("node"), "/usr/bin/node"):
        if not n or not Path(n).exists():
            continue
        r = subprocess.run([n, "-p", "process.versions.node.split('.')[0]"],
                           capture_output=True, text=True)
        if r.returncode != 0:
            continue
        if int(r.stdout) >= OLDEST_NODE_WHOSE_GC_SURVIVES_WASM_MEMORY_GROWTH:
            return n
    return None


NODE = node_whose_gc_survives_wasm_memory_growth()


running = []
MALLOC_GIVES_FREED_BUFFERS_BACK = {"MALLOC_MMAP_THRESHOLD_": "262144"}


def node_running_scripts():
    if not running:
        running.append(subprocess.Popen(
            [NODE, "--no-warnings", "--expose-gc", "--single-threaded-gc",
             str(ONE_NODE_RUNNING_EACH_SCRIPT_IN_A_NEW_SCOPE)],
            env=dict(os.environ, **MALLOC_GIVES_FREED_BUFFERS_BACK),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
    return running[0]


def end_node():
    while running:
        with running.pop() as node:
            node.kill()


def run_in_node(script, *args):
    node = node_running_scripts()
    try:
        node.stdin.write(json.dumps([script, *map(str, args)]) + "\n")
        node.stdin.flush()
        said = json.loads(node.stdout.readline())
    except BaseException:
        end_node()
        raise
    return subprocess.CompletedProcess(args, **said)
