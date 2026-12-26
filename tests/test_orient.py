# SPDX-License-Identifier: GPL-2.0-or-later
import json
import math
import random
import struct
import subprocess

import pytest

from tests.conftest import ROOT, needs_cc
from tests.test_ftweb import (FTWEB, LOAD_THE_SCAN_SERVERS_HOLDERS_JS, NODE,
                              make, needs_wasm, write_synthetic_preview)

WWW = ROOT / "quixote" / "www"
INPUT_SIDE = 256
CONV, GAP, LINEAR = 1, 2, 3
CLASSES = 4
STAND_IN_CONVS = ((3, 8, 3, 2), (8, 16, 3, 2), (16, 16, 1, 1), (16, 16, 3, 2))
PRINT_WITH_A_FILM = "emulsion = generic-neg\n"
ORIENT_BIN_MOST_BYTES_SO_THE_PAGE_FITS_THE_PICO = 140_000


def float32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


def stand_in_layers(seed, logit_scale):
    rng = random.Random(seed)
    layers, parameters = [], []
    for inputs, outputs, kernel, stride in STAND_IN_CONVS:
        layers.append((CONV, inputs, outputs, kernel, stride, 1))
        spread = (2.0 / (inputs * kernel * kernel)) ** 0.5
        parameters.append((
            [rng.gauss(0, spread)
             for _ in range(outputs * inputs * kernel * kernel)],
            [rng.uniform(-0.05, 0.05) for _ in range(outputs)]))
    channels = STAND_IN_CONVS[-1][1]
    layers.append((GAP, channels, channels, 0, 0, 0))
    parameters.append(None)
    layers.append((LINEAR, channels, CLASSES, 0, 0, 0))
    parameters.append((
        [rng.gauss(0, logit_scale / channels)
         for _ in range(CLASSES * channels)], [0.0] * CLASSES))
    return layers, parameters


def eight_bit(weights, outputs):
    per_output = len(weights) // outputs
    scales, quantised = [], []
    for o in range(outputs):
        row = weights[o * per_output:(o + 1) * per_output]
        scale = float32(max(abs(w) for w in row) / 127)
        scales.append(scale)
        quantised += [max(-127, min(127, round(w / scale))) for w in row]
    return scales, quantised


def network_bytes(version, cutoff, layers, parameters):
    head = b"FTOR" + struct.pack("<IIfI", version, INPUT_SIDE, cutoff,
                                 len(layers))
    body = b"".join(struct.pack("<6I", *layer) for layer in layers)
    for layer, held in zip(layers, parameters):
        if held is None:
            continue
        weights, biases = held
        if version == 1:
            body += struct.pack("<%df" % len(weights), *weights)
        else:
            scales, quantised = eight_bit(weights, layer[2])
            pad = -len(quantised) % 4
            body += struct.pack("<%df" % len(scales), *scales)
            body += struct.pack("<%db" % len(quantised), *quantised)
            body += bytes(pad)
        body += struct.pack("<%df" % len(biases), *biases)
    return head + body


def write_stand_in(path, cutoff, seed=271, logit_scale=40.0):
    layers, parameters = stand_in_layers(seed, logit_scale)
    path.write_bytes(network_bytes(1, cutoff, layers, parameters))
    return path


def write_eight_bit_stand_in_and_its_float_twin(folder, cutoff, seed=271,
                                                 logit_scale=4.0):
    layers, parameters = stand_in_layers(seed, logit_scale)
    twin = []
    for layer, held in zip(layers, parameters):
        if held is None:
            twin.append(None)
            continue
        scales, quantised = eight_bit(held[0], layer[2])
        per_output = len(quantised) // layer[2]
        twin.append(([float32(q * scales[k // per_output])
                      for k, q in enumerate(quantised)], held[1]))
    eight = folder / "stand_in_8bit.bin"
    eight.write_bytes(network_bytes(2, cutoff, layers, parameters))
    floats = folder / "stand_in_twin.bin"
    floats.write_bytes(network_bytes(1, cutoff, layers, twin))
    return eight, floats


def read_network(data):
    assert data[:4] == b"FTOR"
    version, side, cutoff, count = struct.unpack_from("<IIfI", data, 4)
    layers = [struct.unpack_from("<6I", data, 20 + 24 * n)
              for n in range(count)]
    at = 20 + 24 * count
    parameters = []
    for kind, inputs, outputs, kernel, _, _ in layers:
        if kind == GAP:
            parameters.append(None)
            continue
        taps = kernel * kernel if kind == CONV else 1
        count = outputs * inputs * taps
        if version == 1:
            weights = struct.unpack_from("<%df" % count, data, at)
            at += 4 * count
        else:
            scales = struct.unpack_from("<%df" % outputs, data, at)
            at += 4 * outputs
            quantised = struct.unpack_from("<%db" % count, data, at)
            at += count + (-count % 4)
            weights = [float32(q * scales[k // (count // outputs)])
                       for k, q in enumerate(quantised)]
        biases = struct.unpack_from("<%df" % outputs, data, at)
        at += 4 * outputs
        parameters.append((weights, biases))
    assert at == len(data) and side == INPUT_SIDE
    return cutoff, layers, parameters


def letterboxed(rgba, width, height):
    np = pytest.importorskip("numpy")
    image = np.frombuffer(bytes(rgba), np.uint8).reshape(height, width, 4)
    x = np.full((3, INPUT_SIDE, INPUT_SIDE), 0.5)
    left, top = (INPUT_SIDE - width) // 2, (INPUT_SIDE - height) // 2
    x[:, top:top + height, left:left + width] = \
        image[:, :, :3].transpose(2, 0, 1) / 255.0
    return x


def reference_logits(data, x):
    np = pytest.importorskip("numpy")
    _, layers, parameters = read_network(data)
    for (kind, inputs, outputs, kernel, stride, relu), held in \
            zip(layers, parameters):
        if kind == CONV:
            weights = np.array(held[0]).reshape(outputs, inputs, kernel,
                                                kernel)
            pad = kernel // 2
            side = x.shape[1]
            out_side = (side + 2 * pad - kernel) // stride + 1
            padded = np.pad(x, ((0, 0), (pad, pad), (pad, pad)))
            y = np.zeros((outputs, out_side, out_side))
            for ky in range(kernel):
                for kx in range(kernel):
                    window = padded[:, ky:ky + stride * (out_side - 1) + 1:stride,
                                    kx:kx + stride * (out_side - 1) + 1:stride]
                    y += np.einsum("oc,chw->ohw", weights[:, :, ky, kx], window)
            y += np.array(held[1])[:, None, None]
            x = np.maximum(y, 0) if relu else y
        elif kind == GAP:
            x = x.mean(axis=(1, 2))
        else:
            weights = np.array(held[0]).reshape(outputs, inputs)
            x = weights @ x + np.array(held[1])
    return x


def softmax(logits):
    np = pytest.importorskip("numpy")
    e = np.exp(logits - logits.max())
    return list(e / e.sum())


def reference_probabilities(data, rgba, width, height, vote=True):
    np = pytest.importorskip("numpy")
    x = letterboxed(rgba, width, height)
    if not vote:
        return softmax(reference_logits(data, x))
    voted = np.zeros(CLASSES)
    for turns in range(CLASSES):
        z = reference_logits(data, np.rot90(x, -turns, axes=(1, 2)))
        voted += [z[(k - turns) % CLASSES] for k in range(CLASSES)]
    return softmax(voted / CLASSES)


def logits_read_per_turn_that_vote(probabilities):
    return [[math.log(probabilities[(j + turns) % CLASSES])
             for j in range(CLASSES)] for turns in range(CLASSES)]


WORKER_WITH_OR_WITHOUT_A_FAKE_GPU_IN_NODE_JS = r"""
(async () => {
  const fs = require("fs"), vm = require("vm"), path = require("path");
  const [www, wasmPath, answersOrEmpty, pv, standIn, calls] = process.argv.slice(1);
  const answers = answersOrEmpty ? JSON.parse(answersOrEmpty) : null;
  let reads = 0;
  if (answers) {
    class FakeBuffer {
      constructor(d) { this.data = new Uint8Array(d.size); }
      async mapAsync(mode, at, n) {
        reads++;
        if (n === 64) this.data.set(new Uint8Array(new Float32Array(answers.splice(0, 4).flat()).buffer), at);
      }
      getMappedRange(at, n) { return this.data.buffer.slice(at, at + n); }
      unmap() {}
      destroy() {}
    }
    const pipeline = { getBindGroupLayout: () => ({}) };
    const device = {
      limits: { maxStorageBufferBindingSize: 1 << 30, maxBufferSize: 1 << 30 },
      lost: new Promise(() => {}),
      createBuffer: d => new FakeBuffer(d),
      createShaderModule: d => ({ code: d.code, getCompilationInfo: async () => ({ messages: [] }) }),
      createComputePipelineAsync: async () => pipeline,
      createComputePipeline: () => pipeline,
      createBindGroup: () => ({}),
      createCommandEncoder: () => ({
        beginComputePass: () => ({ setPipeline() {}, setBindGroup() {}, dispatchWorkgroups() {}, end() {} }),
        copyBufferToBuffer() {},
        finish: () => ({}),
      }),
      queue: { writeBuffer() {}, submit() {} },
      pushErrorScope() {},
      popErrorScope: async () => null,
    };
    Object.defineProperty(globalThis, "navigator", { configurable: true, value: { gpu: {
      requestAdapter: async () => ({ info: { vendor: "nvidia", architecture: "ampere", description: "a fake GPU" },
                                     limits: device.limits, requestDevice: async () => device }) } } });
    Object.assign(globalThis, { GPUBuffer: FakeBuffer, GPUMapMode: { READ: 1, WRITE: 2 },
      GPUBufferUsage: { MAP_READ: 1, MAP_WRITE: 2, COPY_SRC: 4, COPY_DST: 8, UNIFORM: 64, STORAGE: 128 } });
  }
  const waits = new Map();
  let next = 1;
  globalThis.importScripts = name => vm.runInThisContext(fs.readFileSync(path.join(www, name), "utf8"));
  globalThis.fetch = async () => new Response(fs.readFileSync(wasmPath),
    { headers: { "content-type": "application/wasm" } });
  globalThis.self = globalThis;
  globalThis.postMessage = m => {
    const [done, refused] = waits.get(m.id);
    waits.delete(m.id);
    if (m.err) refused(new Error(m.err));
    else done(m.r);
  };
  vm.runInThisContext(fs.readFileSync(path.join(www, "ftweb.js"), "utf8"));
  const ft = (op, ...a) => new Promise((done, refused) => {
    const id = next++;
    waits.set(id, [done, refused]);
    self.onmessage({ data: { id, op, a } });
  });
  """ + LOAD_THE_SCAN_SERVERS_HOLDERS_JS + r"""  const bytes = f => new Uint8Array(fs.readFileSync(f));
  const said = [];
  for (const [op, args] of JSON.parse(calls)) {
    if (op === "STREAM") {
      await ft("streamBegin", bytes(pv + ".raw.cal"), fs.readFileSync(pv + ".raw.txt", "utf8"), null, 0, "24x217");
      const fed = await ft("streamFeed", bytes(pv + ".raw"));
      said.push([...fed.frames, ...(await ft("streamEnd")).frames].map(f => f.n));
      continue;
    }
    const given = args.map(a => (a === "STAND_IN" ? bytes(standIn) : a === "SHIPPED" ? bytes(path.join(www, "orient.bin")) : a));
    said.push(await ft(op, ...given).catch(e => ({ error: e.message })));
  }
  console.log(JSON.stringify({ said, reads, answersLeft: answers ? answers.length : null }));
})().then(() => process.stdout.write("", () => process.exit(0)), e => {
  console.error(e.stack || e.message);
  process.exit(1);
});
"""


@pytest.fixture(scope="module")
def page_wasm():
    make("-C", FTWEB, "wasm", "www")
    return FTWEB / "ftweb.wasm", \
        FTWEB / "ftweb_on_cpu_for_node_without_webgpu.wasm"


def worker(page_wasm, tmp_path, calls, answers=None, cutoff=0.6):
    pv = write_synthetic_preview(tmp_path / "pv")
    stand_in = write_stand_in(tmp_path / "stand_in.bin", cutoff)
    on_gpu, without_webgpu = page_wasm
    r = subprocess.run([NODE, "-e", WORKER_WITH_OR_WITHOUT_A_FAKE_GPU_IN_NODE_JS,
                        str(WWW), str(on_gpu if answers is not None
                                      else without_webgpu),
                        json.dumps([read for frame in answers for read in
                                    logits_read_per_turn_that_vote(frame)])
                        if answers is not None else "",
                        str(pv), str(stand_in), json.dumps(calls)],
                       capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


def rotations(frames):
    return [["rotation", [n]] for n in frames]


SURE_90, SURE_UPRIGHT = [0.1, 0.7, 0.1, 0.1], [0.7, 0.1, 0.1, 0.1]
UNSURE_180, SURE_270 = [0.3, 0.1, 0.5, 0.1], [0.05, 0.05, 0.1, 0.8]


@needs_cc
@needs_wasm
def test_without_webgpu_a_preview_keeps_every_rotation_and_says_nothing(
        page_wasm, tmp_path):
    out = worker(page_wasm, tmp_path, [
        ["printLoad", [PRINT_WITH_A_FILM]], ["STREAM", []],
        ["orientGpu", []], ["orientPreview", [[1, 2, 3]]],
        *rotations([1, 2, 3])])
    _, found, gpu, preview, *turns = out["said"]
    assert found == [1, 2, 3, 4, 5, 6]
    assert gpu == ""
    assert preview == {"frames": []}
    assert turns == [0, 0, 0]


@needs_cc
@needs_wasm
def test_a_network_file_not_pinned_is_refused_and_turns_nothing(
        page_wasm, tmp_path):
    out = worker(page_wasm, tmp_path, [
        ["printLoad", [PRINT_WITH_A_FILM]], ["STREAM", []],
        ["orientGpu", []], ["orientOpen", ["STAND_IN"]],
        ["orientPreview", [[1, 2]]], *rotations([1, 2])],
        answers=[SURE_90, SURE_90])
    _, _, gpu, opened, preview, *turns = out["said"]
    assert gpu == "nvidia ampere a fake GPU"
    assert opened["error"].startswith(
        "orient.bin is not the orientation network")
    assert preview == {"frames": []}
    assert turns == [0, 0]
    assert out["reads"] == 0


@needs_cc
@needs_wasm
@pytest.mark.skipif(not (WWW / "orient.bin").exists(),
                    reason="no trained orient.bin shipped yet")
def test_the_shipped_network_is_the_pinned_one(page_wasm, tmp_path):
    assert (WWW / "orient.bin").stat().st_size <= \
        ORIENT_BIN_MOST_BYTES_SO_THE_PAGE_FITS_THE_PICO
    out = worker(page_wasm, tmp_path, [
        ["printLoad", [PRINT_WITH_A_FILM]], ["STREAM", []],
        ["orientGpu", []], ["orientOpen", ["SHIPPED"]]],
        answers=[])
    assert out["said"][-1] is None


@needs_cc
@needs_wasm
def test_new_frames_at_0_take_the_top_class_at_or_above_the_cutoff(
        page_wasm, tmp_path):
    out = worker(page_wasm, tmp_path, [
        ["printLoad", [PRINT_WITH_A_FILM]], ["STREAM", []],
        ["orientGpu", []], ["orientOpenStandIn", ["STAND_IN"]],
        ["rotate", [3, 180]],
        ["orientPreview", [[1, 2, 3, 4, 5]]], *rotations(range(1, 7)),
        ["printText", []]],
        answers=[SURE_90, SURE_UPRIGHT, UNSURE_180, SURE_270])
    _, _, _, opened, _, preview, *turns, text = out["said"]
    assert opened is None
    assert [(f["n"], f["rotate"]) for f in preview["frames"]] == \
        [(1, 90), (2, 0), (4, 0), (5, 270)]
    assert turns == [90, 0, 180, 0, 270, 0]
    assert "[frame 1]" in text and "rotate = 90" in text
    assert "rotate = 270" in text
    assert out["answersLeft"] == 0


@needs_cc
@needs_wasm
def test_a_turned_frame_keeps_its_rotation_across_a_new_preview(
        page_wasm, tmp_path):
    out = worker(page_wasm, tmp_path, [
        ["printLoad", [PRINT_WITH_A_FILM]], ["STREAM", []],
        ["orientGpu", []], ["orientOpenStandIn", ["STAND_IN"]],
        ["rotate", [2, 270]], ["orientPreview", [[1, 2]]],
        ["STREAM", []], ["orientPreview", [[1, 2, 3]]],
        *rotations([1, 2, 3])],
        answers=[SURE_90, SURE_270])
    preview_again = out["said"][7]
    assert [(f["n"], f["rotate"]) for f in preview_again["frames"]] == \
        [(3, 270)]
    assert out["said"][8:] == [90, 270, 270]
    assert out["answersLeft"] == 0


PAGE_RULES_IN_NODE_JS = r"""
const fs = require("fs"), vm = require("vm"), path = require("path");
const [www, scenario] = process.argv.slice(1);
const asked = [], saved = [], shown = [];
let fetched = 0;
Object.assign(globalThis, {
  frames: [], jobBeforePreviewAgain: "", streamedPreview: {}, pickNextSealedFrame: 0, sel: 1,
  drawMarks() {}, jobs() {}, qStale: () => false, stateOf: () => "pending", pick: async () => {},
  turns: {}, scanSave: () => saved.push(1),
  st: () => { throw new Error("the page said something"); },
  logSay: () => { throw new Error("the page logged something"); },
  scanLog() {}, frameBox() {}, taskRunningLine() {},
});
vm.runInThisContext(fs.readFileSync(path.join(www, "orient.js"), "utf8"));
vm.runInThisContext(fs.readFileSync(path.join(www, "review_preview.js"), "utf8"));
const { gpu, file, refuses } = JSON.parse(scenario);
globalThis.fetch = async () => (fetched++, new Response(file ? new Uint8Array(8) : "", { status: file ? 200 : 404 }));
globalThis.ft = async (op, a) => {
  if (op === "orientGpu") return gpu;
  if (op === "orientOpen") { if (refuses) throw new Error("orient.bin is not the network"); return null; }
  if (op === "orientPreview") {
    asked.push(a);
    shown.push(frames.length);
    return { frames: a.map(n => ({ n, rotate: n % 2 ? 90 : 0, p: [] })) };
  }
  throw new Error("unexpected " + op);
};
(async () => {
  frames = [{ n: 1 }, { n: 2 }];
  streamedPreview = { framesBefore: new Set([1, 2]), oriented: new Set() };
  await sealed({ frames: [{ n: 1 }, { n: 3 }, { n: 4 }, { n: 5 }] }, streamedPreview);
  await sealed({ frames: [{ n: 3 }] }, streamedPreview);
  console.log(JSON.stringify({ asked, turns, saved: saved.length, fetched, shown,
                               frames: frames.map(f => f.n) }));
})().catch(e => { console.error(e.stack || e.message); process.exit(1); });
"""


def page_rules(scenario):
    r = subprocess.run([NODE, "-e", PAGE_RULES_IN_NODE_JS, str(WWW),
                        json.dumps(scenario)],
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


@pytest.mark.skipif(NODE is None, reason="needs node >= 22 (NODE)")
def test_the_page_turns_only_frames_new_in_this_preview_before_showing_them():
    said = page_rules({"gpu": "a GPU", "file": True, "refuses": False})
    assert said["asked"] == [[3, 4, 5]]
    assert said["shown"] == [2]
    assert said["turns"] == {"3": 90, "5": 90} and said["saved"] == 1
    assert said["frames"] == [1, 2, 1, 3, 4, 5, 3]


@pytest.mark.skipif(NODE is None, reason="needs node >= 22 (NODE)")
@pytest.mark.parametrize("scenario", [
    {"gpu": "", "file": True, "refuses": False},
    {"gpu": "a GPU", "file": False, "refuses": False},
    {"gpu": "a GPU", "file": True, "refuses": True}],
    ids=["no-hardware-gpu", "no-orient-bin", "refused-orient-bin"])
def test_the_page_shows_frames_unturned_and_says_nothing_without_the_network(
        scenario):
    said = page_rules(scenario)
    assert said["asked"] == [] and said["turns"] == {} and said["saved"] == 0
    assert said["fetched"] == (0 if scenario["gpu"] == "" else 1)
    assert said["frames"] == [1, 2, 1, 3, 4, 5, 3]


ORIENT_READY_AFTER_THE_GPU_STOPPED_IN_NODE_JS = r"""
const fs = require("fs"), vm = require("vm"), path = require("path");
const [www, orientGpuAnswers] = process.argv.slice(1);
const answers = JSON.parse(orientGpuAnswers);
let gpuAsked = 0;
globalThis.fetch = async () => new Response(new Uint8Array(8));
globalThis.ft = async op => {
  if (op === "orientGpu") {
    const answer = answers[gpuAsked++];
    if (answer === null) throw new Error("the graphics card stopped responding: try again");
    return answer;
  }
  if (op === "orientOpen") return null;
  throw new Error("unexpected " + op);
};
vm.runInThisContext(fs.readFileSync(path.join(www, "orient.js"), "utf8"));
const orientReadyOfThePage = vm.runInThisContext("orientReady");
(async () => {
  const ready = [];
  for (let call = 0; call < 3; call++) ready.push(await orientReadyOfThePage());
  console.log(JSON.stringify({ ready, gpuAsked }));
})().catch(e => { console.error(e.stack || e.message); process.exit(1); });
"""


def orient_ready_three_times(orient_gpu_answers):
    r = subprocess.run([NODE, "-e", ORIENT_READY_AFTER_THE_GPU_STOPPED_IN_NODE_JS, str(WWW),
                        json.dumps(orient_gpu_answers)],
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0, r.stderr
    return json.loads(r.stdout)


@pytest.mark.skipif(NODE is None, reason="needs node >= 22 (NODE)")
def test_a_gpu_that_stopped_leaves_orientation_to_try_again_later():
    assert orient_ready_three_times([None, "a GPU"]) == \
        {"ready": [False, True, True], "gpuAsked": 2}


@pytest.mark.skipif(NODE is None, reason="needs node >= 22 (NODE)")
def test_a_browser_without_a_hardware_gpu_is_asked_about_orientation_once():
    assert orient_ready_three_times([""]) == \
        {"ready": [False, False, False], "gpuAsked": 1}


def test_the_reference_reads_eight_bit_weights_as_their_float_twin(tmp_path):
    eight, twin = write_eight_bit_stand_in_and_its_float_twin(tmp_path, 0.5)
    def as_lists(network):
        cutoff, layers, parameters = network
        return cutoff, layers, [held and [list(held[0]), list(held[1])]
                                for held in parameters]
    assert as_lists(read_network(eight.read_bytes())) == \
        as_lists(read_network(twin.read_bytes()))
    assert len(eight.read_bytes()) < len(twin.read_bytes()) / 3
