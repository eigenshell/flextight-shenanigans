// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
importScripts("gpu.js");
let X, M, w;
const enc = new TextEncoder(), dec = new TextDecoder();
const u8 = () => new Uint8Array(M.buffer);
const WASI_ERRNO_SPIPE = 70;
const wasiStubsForLibc = {
  fd_write(fd, iov, n, nw) {
    const v = new DataView(M.buffer);
    let k = 0;
    for (let i = 0; i < n; i++) k += v.getUint32(iov + i * 8 + 4, true);
    v.setUint32(nw, k, true);
    return 0;
  },
  fd_close: () => 0,
  fd_seek: () => WASI_ERRNO_SPIPE,
  clock_time_get(id, prec, out) {
    new DataView(M.buffer).setBigUint64(out, BigInt(Date.now()) * 1000000n, true);
    return 0;
  },
};
const GPU_BROWSER_TOO_OLD = "this browser is too old for dust removal and noise reduction: use a current Chrome or Edge";
async function openGpu() {
  if (typeof WebAssembly.Suspending !== "function") {
    return { error: GPU_BROWSER_TOO_OLD, detail: "WebAssembly.Suspending (JSPI) missing" };
  }
  if (!self.QxGpu) return { error: GPU_BROWSER_TOO_OLD, detail: "gpu.js not loaded in the engine worker" };
  try {
    return await self.QxGpu.open();
  } catch (e) {
    return { error: "the graphics card could not be opened", detail: "WebGPU: " + (e && e.message || e) };
  }
}
const NETWORK_SEAM_CALLS = ["buffer", "write", "bind", "dispatch", "copy", "submit", "read", "release"];
function gpuImports(opened) {
  const needed = () => { throw Object.assign(new Error(opened.error), { detail: opened.detail }); };
  return {
    ...(self.QxGpu
      ? self.QxGpu.networkImports(opened.gpu, () => M)
      : Object.fromEntries(NETWORK_SEAM_CALLS.map((call) => ["net_" + call, needed]))),
    quantise_jpeg_blocks: opened.gpu
      ? new WebAssembly.Suspending((rows, width, blockRows, tables, coefficients) =>
          self.QxGpu.quantiseJpegBlocks(opened.gpu, M, rows, width, blockRows, tables, coefficients))
      : needed,
    reduce_noise: opened.gpu
      ? new WebAssembly.Suspending((pixels, width, height, settings) =>
          self.QxGpu.reduceNoise(opened.gpu, M, pixels, width, height, settings))
      : needed,
    develop_open: opened.gpu
      ? new WebAssembly.Suspending((frame) => self.QxGpu.openDevelop(opened.gpu, M, frame))
      : needed,
    develop_band: opened.gpu
      ? new WebAssembly.Suspending((develop, rows, rowCount, firstRow, coefficients, thumbSums) =>
          self.QxGpu.developBand(opened.gpu, M, develop, rows, rowCount, firstRow, coefficients, thumbSums))
      : needed,
    develop_close: opened.gpu ? (develop) => self.QxGpu.closeDevelop(opened.gpu, develop) : needed,
  };
}
const EXPORTS_THAT_AWAIT_GPU = ["ftw_jpeg_lines", "ftw_jpeg_end", "ftw_render_rows",
                                "ftw_render_end", "ftw_preview_print", "ftw_dust_rows",
                                "ftw_orient_preview"];
let gpuOpened = null;
const DUST_CHROMIUM_LINUX_GPU_FLAGS = "Chromium on Linux: --enable-unsafe-webgpu " +
  "--enable-features=ForceEnableWebGpuInterop; chrome://gpu says what WebGPU runs on";
const DUST_CHROMIUM_LINUX_HINT = ": on Linux, turn on WebGPU in chrome://flags";
function dustRefusalText(refused) {
  if (refused.hasNoWebGpu) return "this browser has no WebGPU, which dust removal needs: use Chrome or Edge";
  if (refused.hasNoAdapter) return "dust removal found no graphics card to run on" + DUST_CHROMIUM_LINUX_HINT;
  if (refused.isSoftware) {
    return "dust removal needs a graphics card, and this browser runs WebGPU without one" + DUST_CHROMIUM_LINUX_HINT;
  }
  return refused.error;
}
const LOAD_WGSL_OF_EACH_NETWORK = {
  dust: () => importScripts("dust_wgsl.js"),
  orient: () => importScripts("orient_wgsl.js"),
};
function wgslOf(network) {
  if (!(self.QxWgsl && self.QxWgsl[network])) LOAD_WGSL_OF_EACH_NETWORK[network]();
  return self.QxWgsl[network];
}
const reopenTheGpuIfLost = async () => {
  if (gpuOpened.gpu) await self.QxGpu.reopenIfLost(gpuOpened.gpu);
};
const gpuReopenings = () => (gpuOpened.gpu ? gpuOpened.gpu.reopenings : 0);
const networkLoadedOnTheGpu = {};
function loadNetwork(network, loadIntoEngine, bytes) {
  withPut([bytes], (p, n) => ok(loadIntoEngine(w, p, n)));
  networkLoadedOnTheGpu[network] = { loadIntoEngine, bytes, reopenings: gpuReopenings() };
  return null;
}
async function loadNetworkAgainIfTheGpuWasReopened(network) {
  const loaded = networkLoadedOnTheGpu[network];
  if (!loaded) return;
  await reopenTheGpuIfLost();
  if (loaded.reopenings === gpuReopenings()) return;
  await self.QxGpu.openNetwork(gpuOpened, network, wgslOf(network));
  loadNetwork(network, loaded.loadIntoEngine, loaded.bytes);
}
function unwindingTheShadowStackWhenItThrows(exported, stackPointer) {
  return (...a) => {
    const before = stackPointer.value;
    const unwound = e => {
      stackPointer.value = before;
      throw e;
    };
    try {
      const r = exported(...a);
      return r instanceof Promise ? r.catch(unwound) : r;
    } catch (e) {
      return unwound(e);
    }
  };
}
const ready = (async () => {
  gpuOpened = await openGpu();
  const r = await WebAssembly.instantiateStreaming(fetch("ftweb.wasm"),
    { wasi_snapshot_preview1: wasiStubsForLibc, qx_gpu: gpuImports(gpuOpened) });
  X = { ...r.instance.exports };
  if (typeof WebAssembly.promising === "function") {
    for (const name of EXPORTS_THAT_AWAIT_GPU) X[name] = WebAssembly.promising(X[name]);
  }
  const stackPointer = r.instance.exports.__stack_pointer;
  if (stackPointer) {
    for (const [name, exported] of Object.entries(X)) {
      if (typeof exported === "function") X[name] = unwindingTheShadowStackWhenItThrows(exported, stackPointer);
    }
  }
  M = X.memory;
  if (X._initialize) X._initialize();
  w = X.ftw_new();
})();

function put(bytes, withNulAfter) {
  const p = X.ftw_alloc(bytes.length + (withNulAfter ? 1 : 0));
  u8().set(bytes, p);
  if (withNulAfter) u8()[p + bytes.length] = 0;
  return p;
}
function cstr(p) {
  const m = u8();
  let e = p;
  while (m[e]) e++;
  return dec.decode(m.subarray(p, e));
}
function ok(rc) {
  if (rc < 0) throw new Error(cstr(X.ftw_error(w)));
  return rc;
}
const outOf = e => u8().slice(X.ftw_out(e), X.ftw_out(e) + X.ftw_out_len(e));
const out = () => outOf(w);
const text = () => dec.decode(out());
function withPut(args, callWithPointerLengthPairs) {
  const encodedArgs = args.map(a => (typeof a === "string" ? enc.encode(a) : a));
  const heapPointers = encodedArgs.map((b, i) => (b == null ? 0 : put(b, typeof args[i] === "string")));
  try {
    return callWithPointerLengthPairs(...heapPointers.flatMap((p, i) => [p, encodedArgs[i] == null ? 0 : encodedArgs[i].length]));
  } finally {
    heapPointers.forEach(p => p && X.ftw_release(p));
  }
}
async function withPutWaiting(args, callWithPointerLengthPairs) {
  const encodedArgs = args.map(a => (typeof a === "string" ? enc.encode(a) : a));
  const heapPointers = encodedArgs.map((b, i) => (b == null ? 0 : put(b, typeof args[i] === "string")));
  try {
    return await callWithPointerLengthPairs(...heapPointers.flatMap((p, i) => [p, encodedArgs[i] == null ? 0 : encodedArgs[i].length]));
  } finally {
    heapPointers.forEach(p => p && X.ftw_release(p));
  }
}
const FAULTY_ACTIONS = ["add", "remove", "ignore"];
const load = fn => t => (withPut([t], (...a) => ok(fn(w, ...a))), null);
function withInts(numbers, callWithPointerCount) {
  if (numbers == null || numbers.length === 0) return callWithPointerCount(0, 0);
  const p = X.ftw_alloc(numbers.length * 4);
  try {
    new Int32Array(M.buffer, p, numbers.length).set(numbers);
    return callWithPointerCount(p, numbers.length);
  } finally {
    X.ftw_release(p);
  }
}
function withF64(numbers, callWithPointerCount) {
  const p = X.ftw_alloc(numbers.length * 8);
  try {
    new Float64Array(M.buffer, p, numbers.length).set(numbers);
    return callWithPointerCount(p, numbers.length);
  } finally {
    X.ftw_release(p);
  }
}
function ints(n, f) {
  const p = X.ftw_alloc(n * 4);
  try {
    const k = f(p);
    return Array.from(new Int32Array(M.buffer, p, n)).slice(0, k < 0 ? 0 : Math.min(k, n));
  } finally {
    X.ftw_release(p);
  }
}

let renderEngine = 0;
function renderEngineFree() {
  if (renderEngine) X.ftw_free(renderEngine);
  renderEngine = 0;
}
function renderOk(rc) {
  if (rc < 0) throw new Error(cstr(X.ftw_error(renderEngine)));
  return rc;
}
const renderOut = () => outOf(renderEngine);
function renderEngineNeed() {
  if (!renderEngine) throw new Error("render: none begun");
}

let lookEngine = 0;
function lookEngineFree() {
  if (lookEngine) X.ftw_free(lookEngine);
  lookEngine = 0;
}
function lookOk(rc) {
  if (rc < 0) throw new Error(cstr(X.ftw_error(lookEngine)));
  return rc;
}
function lookEngineNeed() {
  if (!lookEngine) throw new Error("look: none begun");
}
function lookPrintOf(printInto) {
  lookEngineNeed();
  const p = X.ftw_alloc(8);
  try {
    lookOk(printInto(p));
    const d = new Int32Array(M.buffer, p, 2), width = d[0], height = d[1],
      { bytes: rgba, fields } = outAndFieldsOf(lookEngine),
      o = fields.orientation;
    return { w: width, h: height, orientation: o === undefined ? 1 : o, rgba };
  } finally {
    X.ftw_release(p);
  }
}
function lookRecipe(recipe) {
  withPut([recipe.emulsion], p => lookOk(X.ftw_print_new(lookEngine, p)));
  withPut([recipe.paper], p => lookOk(X.ftw_print_paper(lookEngine, p)));
  lookOk(X.ftw_print_clicks(lookEngine, recipe.frame, recipe.cmyd[0], recipe.cmyd[1], recipe.cmyd[2], recipe.cmyd[3]));
  lookOk(X.ftw_print_set_tone(lookEngine, recipe.frame, ...recipe.tone));
  lookOk(X.ftw_print_rotate(lookEngine, recipe.frame, recipe.rotate));
}

async function rgbaOf(printExport, frame, edgePx) {
  const p = X.ftw_alloc(8);
  try {
    ok(await printExport(w, frame, edgePx, p, p + 4));
    const d = new Int32Array(M.buffer, p, 2);
    return { w: d[0], h: d[1], rgba: out() };
  } finally {
    X.ftw_release(p);
  }
}

function fieldsOf(e) {
  if (X.ftw_text_fields(e) < 0) throw new Error(cstr(X.ftw_error(e)));
  return JSON.parse(cstr(X.ftw_fields(e)));
}
const outAndFieldsOf = e => ({ bytes: outOf(e), fields: fieldsOf(e) });

const ops = {
  version: () => (ok(X.ftw_version(w)), text()),
  emulsions: () => (ok(X.ftw_emulsions(w)), JSON.parse(text())),
  papers: () => (ok(X.ftw_papers(w)), JSON.parse(text())),
  frameEstimate: (plannedJobText, n, isSinglePass, strip) => {
    X.ftw_single_pass(w, isSinglePass ? 1 : 0);
    return withPut([plannedJobText, strip || ""], (p, k, s) =>
      (ok(X.ftw_frame_estimate(w, p, k, n, s)), JSON.parse(text())));
  },
  resolutions: (ppis, holder) => withF64(ppis, (p, n) =>
    withPut([holder || ""], (h, k) => (ok(X.ftw_resolutions(w, p, n, h, k)), JSON.parse(text())))),
  holders: () => (ok(X.ftw_holders(w)), JSON.parse(text())),
  holdersLoad: (scanServerHoldersJson) => load(X.ftw_holders_load)(scanServerHoldersJson),
  lens: t => load(X.ftw_lens)(t),
  motorPositionsImport: t => withPut([t], (...a) => (ok(X.ftw_motor_positions_import(w, ...a)), JSON.parse(text()))),
  motorPositionsExport: (focusTxt, focusmap, scannerId) =>
    withPut([focusTxt, focusmap, scannerId], (...a) => (ok(X.ftw_motor_positions_export(w, ...a)), JSON.parse(text()))),
  darkCollect: (calBytes, partHead, faulBytes, boot, task) =>
    withPut([calBytes, partHead, faulBytes], (...a) => (ok(X.ftw_dark_collect(w, ...a, boot, task)), null)),
  darkFold: (historyBytes, faultyTxt, scannerId) =>
    withPut([historyBytes, faultyTxt, scannerId], (ph, nh, pf, nf, ps) => {
      const count = ok(X.ftw_dark_fold(w, ph, nh, pf, nf, ps));
      return { count, history: out() };
    }),
  darkForget: count => (ok(X.ftw_dark_forget(w, count)), null),
  faultyState: (historyBytes, faultyTxt, scannerId) =>
    withPut([historyBytes, faultyTxt, scannerId], (ph, nh, pf, nf, ps) =>
      (ok(X.ftw_faulty_state(w, ph, nh, pf, nf, ps)), JSON.parse(text()))),
  faultyChange: (faultyTxt, scannerId, action, pixel, channelBits) =>
    withPut([faultyTxt, scannerId], (pf, nf, ps) =>
      (ok(X.ftw_faulty_change(w, pf, nf, ps, FAULTY_ACTIONS.indexOf(action), pixel, channelBits)), text())),
  dmaxLoad: t => load(X.ftw_dmax_load)(t),
  dmaxMeasure: (calBytes, metaText, takenDate) =>
    withPut([calBytes, metaText, takenDate], (...a) => (ok(X.ftw_dmax_measure(w, ...a)), text())),
  job: t => load(X.ftw_job_load)(t),
  planLoad: t => load(X.ftw_plan_load)(t),
  plan: (previewPxPerFrame, probePerFrame) => withF64(previewPxPerFrame, (p, n) => {
    const windows = withInts(probePerFrame, (pk) => ok(X.ftw_plan(w, p, pk, n)));
    ok(X.ftw_job_text(w));
    return { windows, text: text() };
  }),
  jobText: () => (ok(X.ftw_job_text(w)), text()),
  jobJson: t => withPut([t || null], (...a) => (ok(X.ftw_job_json(w, ...a)), JSON.parse(text()))),
  frameBox: (f, boxXywhPreviewPx, meta) => withF64(boxXywhPreviewPx, p =>
    withPut([meta || null], (...m) => (ok(X.ftw_frame_box(w, f, p, ...m)), text()))),
  frameAdd: (boxXywhPreviewPx, meta) => withF64(boxXywhPreviewPx, p =>
    withPut([meta || null], (...m) => (ok(X.ftw_frame_add(w, p, ...m)), JSON.parse(text())))),
  frameSplit: (f, atPreviewPx, meta) =>
    withPut([meta || null], (...m) => (ok(X.ftw_frame_split(w, f, atPreviewPx, ...m)), JSON.parse(text()))),
  frameMerge: (f, meta) =>
    withPut([meta || null], (...m) => (ok(X.ftw_frame_merge(w, f, ...m)), JSON.parse(text()))),
  framesSet: t => withPut([t], (...a) => (ok(X.ftw_frames_set(w, ...a)), JSON.parse(text()))),
  framesRedetect: (oldJobText, meta) =>
    withPut([oldJobText, meta || null], (...a) => (ok(X.ftw_frames_redetect(w, ...a)), JSON.parse(text()))),
  printLoad: t => load(X.ftw_print_load)(t),
  printNew: id => withPut([id], p => (ok(X.ftw_print_new(w, p)), null)),
  printEmulsion: id => withPut([id], p => ok(X.ftw_print_emulsion(w, p))),
  printPaper: paperIdOrEmptyForOwn => withPut([paperIdOrEmptyForOwn], p => (ok(X.ftw_print_paper(w, p)), text())),
  framePaper: (f, paperIdOrEmptyForNone) => withPut([paperIdOrEmptyForNone], p => (ok(X.ftw_print_frame_paper(w, f, p)), null)),
  paperOfFrame: f => (ok(X.ftw_print_paper_of(w, f)), text()),
  printFilm: () => (ok(X.ftw_print_film(w)), JSON.parse(text())),
  printGet: f => ints(4, p => (ok(X.ftw_print_get(w, f, p)), 4)),
  clicks: (f, k) => (ok(X.ftw_print_clicks(w, f, k[0], k[1], k[2], k[3])), null),
  printGetTone: f => ints(4, p => (ok(X.ftw_print_get_tone(w, f, p)), 4)),
  tone: (f, tone) => (ok(X.ftw_print_set_tone(w, f, ...tone)), null),
  rotate: (f, deg) => (ok(X.ftw_print_rotate(w, f, deg)), null),
  rotation: f => ok(X.ftw_print_rotation(w, f)),
  setName: (f, n) => withPut([n], p => (ok(X.ftw_print_set_name(w, f, p)), null)),
  printText: () => (ok(X.ftw_print_text(w)), text()),
  printState: () => (ok(X.ftw_print_state(w)), JSON.parse(text())),
  previewPrint: (f, edge) => rgbaOf(X.ftw_preview_print, f, edge),
  previewPx: () => X.ftw_preview_px(),
  previewFrame: f => {
    ok(X.ftw_preview_frame(w, f));
    const { bytes: rows, fields: k } = outAndFieldsOf(w);
    return { rows, columns: k.columns, count: k.rows };
  },
  previewDust: (f, cleanedRowsOrNull) => withPut([cleanedRowsOrNull], (p, n) => (ok(X.ftw_preview_dust(w, f, p, n)), null)),
  previewDusted: f => ok(X.ftw_preview_dusted(w, f)),
  detail: (f, detail) => (ok(X.ftw_detail(w, f, detail.nr_sensor, detail.nr_chroma)), null),
  liveBegin: (calBytes, px) => withPut([calBytes], (p, n) => (ok(X.ftw_live_begin(w, p, n, px)), null)),
  liveRows: (raw, px) => withPut([raw], (p, n) => {
    const h = ok(X.ftw_live_rows(w, p, n >> 1, px));
    return { w: px, h, rgba: out() };
  }),
  stripPrint(edgePx, frameWhosePaper) {
    const p = X.ftw_alloc(8);
    try {
      const rows = ok(X.ftw_strip_print_on_paper_of(w, frameWhosePaper || 0, edgePx, p, p + 4));
      const d = new Int32Array(M.buffer, p, 2);
      return { w: d[0], h: d[1], rows, rgba: out() };
    } finally {
      X.ftw_release(p);
    }
  },
  streamBegin: (cal, meta, faul, slide, scanHolder, firstFrame) =>
    withPut([cal, faul, meta, scanHolder || ""], (...a) =>
      (ok(X.ftw_stream_begin(w, ...a, slide ? 1 : 0, firstFrame ?? 1)), null)),
  streamFeed: raw => withPut([raw], (...a) => (ok(X.ftw_stream_feed(w, ...a)), JSON.parse(text()))),
  streamEnd: () => (ok(X.ftw_stream_end(w)), JSON.parse(text())),
  decodeTable: name => withPut([name], p => (ok(X.ftw_decode_table(w, p)), out())),
  darkOffsets: (cal, samplesPerLine) =>
    withPut([cal], (...a) => (ok(X.ftw_dark_offsets(w, ...a, samplesPerLine)), out())),
  streamWindows: t => withPut([t], (...a) => ok(X.ftw_stream_windows(w, ...a))),
  previewDng: (description, date) =>
    withPut([description, date], (...a) => {
      ok(X.ftw_preview_dng(w, ...a));
      const dng = out();
      X.ftw_out_release(w);
      return dng;
    }),
  previewLoad: dng => withPut([dng], (...a) => (ok(X.ftw_preview_load(w, ...a)), null)),
  tasks: (strip, isSinglePass) => {
    X.ftw_single_pass(w, isSinglePass ? 1 : 0);
    return withPut([strip], (ps) => (ok(X.ftw_tasks(w, ps)), JSON.parse(text())));
  },
  scanKeys: (frames, targetPx, scanHeader) =>
    withInts(frames, (p, n) => withPut([scanHeader], (...header) =>
      (ok(X.ftw_scan_keys(w, p, n, targetPx, ...header)), text()))),
  probeAdd: (offset, raw, cal, meta, faul) =>
    withPut([raw, cal, faul, meta], (...a) => (ok(X.ftw_probe_add(w, offset, ...a)), JSON.parse(text()))),
  focusSweepBegin: (focusTxtOrEmpty, scannerIdOrEmpty) =>
    withPut([focusTxtOrEmpty, scannerIdOrEmpty], (p, n, id) => (ok(X.ftw_focus_sweep_begin(w, p, n, id)), null)),
  focusSweepPreviewBegin: (cal, meta, faul, isSlide) =>
    withPut([cal, faul, meta], (...a) => (ok(X.ftw_focus_sweep_preview_begin(w, ...a, isSlide ? 1 : 0)), null)),
  focusSweepPreviewFeed: (raw) => withPut([raw], (...a) => (ok(X.ftw_focus_sweep_preview_feed(w, ...a)), null)),
  focusSweepPreviewEnd: () => (ok(X.ftw_focus_sweep_preview_end(w)), null),
  focusSweepNext: () => (ok(X.ftw_focus_sweep_next(w)), JSON.parse(text())),
  focusSweepAdd: (offset, raw, cal, meta, faul) =>
    withPut([raw, cal, faul, meta], (...a) => (ok(X.ftw_focus_sweep_add(w, offset, ...a)), null)),
  focusmapUse: (holder) =>
    withPut([holder], (p) => (ok(X.ftw_focusmap_use(w, p)), null)),
  focusmapPeak: (bucket, offset, crops, miss, width, top, date) =>
    (ok(X.ftw_focusmap_peak(w, bucket, offset, crops, miss, width, top, date)), text()),
  focusStripLoad: (focusTextOrNull) => withPut([focusTextOrNull || null], (...a) => ok(X.ftw_focus_strip_load(w, ...a))),
  focusStripPut: (frame, band, bucket, offset, top) =>
    (ok(X.ftw_focus_strip_put(w, frame, band, bucket, offset, top)), text()),
  filmShift: (frame, scanLinesPerLineGiven, raw, cal, meta, faul) =>
    withPut([raw, cal, faul, meta], (...a) =>
      (ok(X.ftw_film_shift(w, frame, scanLinesPerLineGiven, ...a)), JSON.parse(text()))),
  filmShiftForget: () => (ok(X.ftw_film_shift_forget(w)), text()),
  edgeBegin: (bucket, cal, meta, alongMm, previewMetaOrNull) =>
    withPut([cal, meta, previewMetaOrNull || null], (pc, nc, pm, nm, ...pp) =>
      (ok(X.ftw_edge_begin(w, bucket, pc, nc, pm, nm, alongMm, ...pp)), null)),
  edgeLines: (raw) => withPut([raw], (...a) => (ok(X.ftw_edge_lines(w, ...a)), JSON.parse(text()))),
  edgeEnd: () => (ok(X.ftw_edge_end(w)), JSON.parse(text())),
  edgeJoin: (isNewStrip) => (ok(X.ftw_edge_join(w, isNewStrip ? 1 : 0)), text()),
  focusCalibration: (ppi, bin) => (ok(X.ftw_focus_calibration(w, ppi, bin)), JSON.parse(text())),
  regionSharp: (raw, cal, meta, faul, x0, nx) =>
    withPut([raw, cal, faul, meta], (...a) =>
      (ok(X.ftw_region_sharpness(w, ...a, x0, nx)), JSON.parse(text()))),
  jpegBegin: (frame, cal, meta, faul, thumbEdgePx) =>
    withPut([cal, faul || null, meta], (...a) =>
      ({ handle: ok(X.ftw_jpeg_begin(w, frame, ...a, thumbEdgePx || 0)), jpg: out(),
         paper: (ok(X.ftw_print_paper_of(w, frame)), text()) })),
  feed: (dngHandles, jpegHandles, raw) => withPutWaiting([raw], async (p, n) => {
    const each = async (hs, f, key) => {
      const got = [];
      for (const h of hs) {
        try {
          const left = ok(await f(w, h, p, n));
          got.push({ left, [key]: out() });
        } catch (e) {
          got.push({ err: String(e && e.message || e) });
        }
      }
      return got;
    };
    return { dng: await each(dngHandles, X.ftw_dng_lines, "bytes"),
             jpeg: await each(jpegHandles, X.ftw_jpeg_lines, "jpg") };
  }),
  dngBegin: (frame, cal, meta, faul, description, date) =>
    withPut([cal, faul || null, meta, description, date], (...a) => {
      const handle = ok(X.ftw_dng_begin(w, frame, ...a));
      const { bytes: head, fields } = outAndFieldsOf(w);
      return { handle, head, box: fields.box };
    }),
  dngEnd: handle => (ok(X.ftw_dng_end(w, handle)), JSON.parse(text())),
  dngAbort: handle => (ok(X.ftw_dng_abort(w, handle)), null),
  jpegEnd: async handle => {
    const k = ok(await X.ftw_jpeg_end(w, handle)), o = out();
    return { jpg: o.slice(0, k), thumb: o.length > k ? o.slice(k) : null, text: cstr(X.ftw_text(w)) };
  },
  jpegAbort: handle => (ok(X.ftw_jpeg_abort(w, handle)), null),
  dngHeadBytes: () => X.ftw_dng_head_bytes(),
  sha256Begin: () => (ok(X.ftw_sha256_begin(w)), null),
  sha256Update: b => withPut([b], (...a) => (ok(X.ftw_sha256_update(w, ...a)), null)),
  sha256End: () => (ok(X.ftw_sha256_end(w)), JSON.parse(text())),
  renderBegin: (recipe, dngHead, dngSizeBytes) => {
    renderEngineFree();
    renderEngine = X.ftw_new();
    try {
      withPut([recipe.emulsion], p => renderOk(X.ftw_print_new(renderEngine, p)));
      withPut([recipe.paper], p => renderOk(X.ftw_print_paper(renderEngine, p)));
      renderOk(X.ftw_print_clicks(renderEngine, recipe.frame, recipe.cmyd[0], recipe.cmyd[1], recipe.cmyd[2], recipe.cmyd[3]));
      renderOk(X.ftw_print_set_tone(renderEngine, recipe.frame, ...recipe.tone));
      renderOk(X.ftw_print_rotate(renderEngine, recipe.frame, recipe.rotate));
      if (recipe.detail) renderOk(X.ftw_detail(renderEngine, recipe.frame, recipe.detail.nr_sensor, recipe.detail.nr_chroma));
      if (recipe.job) withPut([recipe.job], (p, n) => renderOk(X.ftw_job_load(renderEngine, p, n)));
      withPut([dngHead], (p, n) => renderOk(X.ftw_render_begin(renderEngine, recipe.frame, p, n, dngSizeBytes, recipe.thumb || 0)));
      const { bytes: jpg, fields: k } = outAndFieldsOf(renderEngine);
      return { jpg, rows: k.rows, columns: k.columns, data: k.data, rowBytes: k.row_bytes };
    } catch (e) {
      renderEngineFree();
      throw e;
    }
  },
  renderMeasure: rows => {
    renderEngineNeed();
    return withPut([rows], (p, n) => ({ left: renderOk(X.ftw_render_measure(renderEngine, p, n)), jpg: renderOut() }));
  },
  renderRows: rows => {
    renderEngineNeed();
    return withPutWaiting([rows], async (p, n) =>
      ({ left: renderOk(await X.ftw_render_rows(renderEngine, p, n)), jpg: renderOut() }));
  },
  renderEnd: async () => {
    renderEngineNeed();
    try {
      const k = renderOk(await X.ftw_render_end(renderEngine)), o = renderOut();
      return { jpg: o.slice(0, k), thumb: o.length > k ? o.slice(k) : null, text: cstr(X.ftw_text(renderEngine)) };
    } finally {
      renderEngineFree();
    }
  },
  renderAbort: () => (renderEngineFree(), null),
  lookBegin: (recipe, dngHead, dngSizeBytes) => {
    lookEngineFree();
    lookEngine = X.ftw_new();
    try {
      lookRecipe(recipe);
      if (recipe.job) withPut([recipe.job], (p, n) => lookOk(X.ftw_job_load(lookEngine, p, n)));
      withPut([dngHead], (p, n) => lookOk(X.ftw_look_begin(lookEngine, recipe.frame, p, n, dngSizeBytes, recipe.edge)));
      const k = fieldsOf(lookEngine);
      return { rows: k.rows, columns: k.columns, data: k.data, rowBytes: k.row_bytes, rowStep: k.row_step,
               width: k.width, height: k.height, lookPpi: k.look_ppi };
    } catch (e) {
      lookEngineFree();
      throw e;
    }
  },
  look_lone_dng: (recipe, dng_head, dng_size_bytes) => {
    lookEngineFree();
    lookEngine = X.ftw_new();
    try {
      withPut([dng_head], (p, n) => lookOk(X.ftw_look_lone_dng(lookEngine, p, n, dng_size_bytes, recipe.edge)));
      const said = JSON.parse(dec.decode(outOf(lookEngine))), fields = fieldsOf(lookEngine),
        emulsion = said.emulsion || recipe.emulsion;
      lookRecipe({ ...recipe, frame: said.frame, emulsion });
      return { rows: fields.rows, columns: fields.columns, data: fields.data, rowBytes: fields.row_bytes,
               rowStep: fields.row_step, width: fields.width, height: fields.height, lookPpi: fields.look_ppi,
               frame: said.frame, emulsion, scan: said.scan };
    } catch (e) {
      lookEngineFree();
      throw e;
    }
  },
  lookSet: recipe => (lookEngineNeed(), lookRecipe(recipe), null),
  lookRows: (intoCleanedCopy, rows) =>
    (lookEngineNeed(), withPut([rows], (p, n) => lookOk(X.ftw_look_rows(lookEngine, intoCleanedCopy ? 1 : 0, p, n)))),
  lookScannedRows: () => {
    lookEngineNeed();
    lookOk(X.ftw_look_scanned_dng_rows(lookEngine));
    const { bytes: rows, fields: k } = outAndFieldsOf(lookEngine);
    return { rows, columns: k.columns, count: k.rows };
  },
  lookPrint: (cleanedCopy, edgePx) => lookPrintOf((p) => X.ftw_look_print(lookEngine, cleanedCopy ? 1 : 0, edgePx, p, p + 4)),
  lookPrintBase: (edgePx) => lookPrintOf((p) => X.ftw_look_print_base(lookEngine, edgePx, p, p + 4)),
  lookEnd: () => (lookEngineFree(), null),
  scanState: t => withPut([t], (...a) => (ok(X.ftw_scan_state(w, ...a)), JSON.parse(text()))),
  scanCheck: t => withPut([t], (...a) => (ok(X.ftw_scan_check(w, ...a)), text())),
  jobIsStructural: t => withPut([t], (...a) => X.ftw_job_is_structural(w, ...a) === 1),
  jobChanged: (was, now) =>
    withPut([was, now], (...a) => (ok(X.ftw_job_changed(w, ...a)), JSON.parse(text()))),
  jobWithProbes: (jobText, frameProbePairs, probeDefault) => withPut([jobText], (p, n) => withInts(frameProbePairs, (q, k) =>
    (ok(X.ftw_job_with_probes(w, p, n, q, k >> 1, probeDefault)), text()))),
  libraryState: t => withPut([t], (...a) => (ok(X.ftw_library_state(w, ...a)), JSON.parse(text()))),
  libraryNew: () => (ok(X.ftw_library_new(w)), text()),
  keymaps: () => (ok(X.ftw_keymaps(w)), JSON.parse(text())),
  dustGpu: async () => {
    await reopenTheGpuIfLost();
    const refused = self.QxGpu.refusalOf(gpuOpened);
    if (refused) {
      const linuxFlags = refused.hasNoAdapter || refused.isSoftware ? "; " + DUST_CHROMIUM_LINUX_GPU_FLAGS : "";
      throw Object.assign(new Error(dustRefusalText(refused)), { detail: refused.detail + linuxFlags });
    }
    return self.QxGpu.openNetwork(gpuOpened, "dust", wgslOf("dust"));
  },
  gpuState: () => {
    const refused = gpuOpened.gpu ? self.QxGpu.refusalOf(gpuOpened) : gpuOpened;
    const why = !refused ? "" : refused.isSoftware
      ? "WebGPU runs on the CPU here (" + gpuOpened.gpu.adapterName + "), not on a graphics card"
      : refused.error;
    return { canDevelop: !refused, why, adapter: gpuOpened.gpu ? gpuOpened.gpu.adapterName : "" };
  },
  orientGpu: async () => {
    await reopenTheGpuIfLost();
    return self.QxGpu.refusalOf(gpuOpened) ? "" : self.QxGpu.openNetwork(gpuOpened, "orient", wgslOf("orient"));
  },
  orientOpen: bytes => loadNetwork("orient", X.ftw_orient_open, bytes),
  orientOpenStandIn: bytes => loadNetwork("orient", X.ftw_orient_open_stand_in, bytes),
  orientPreview: async frames => {
    await loadNetworkAgainIfTheGpuWasReopened("orient");
    const p = frames.length ? X.ftw_alloc(frames.length * 4) : 0;
    try {
      if (p) new Int32Array(M.buffer, p, frames.length).set(frames);
      ok(await X.ftw_orient_preview(w, p, frames.length));
      return JSON.parse(text());
    } finally {
      if (p) X.ftw_release(p);
    }
  },
  dustOpen: bytes => loadNetwork("dust", X.ftw_dust_open, bytes),
  dustBegin: async (columns, rows, ppi, isCheckBeforeTheGpuOpens) => {
    if (!isCheckBeforeTheGpuOpens) await loadNetworkAgainIfTheGpuWasReopened("dust");
    return ok(X.ftw_dust_begin(w, columns, rows, ppi, isCheckBeforeTheGpuOpens ? 1 : 0));
  },
  dustRows: (handle, rows) => withPutWaiting([rows], async (p, n) => (ok(await X.ftw_dust_rows(w, handle, p, n)), out())),
  dustEnd: handle => (ok(X.ftw_dust_end(w, handle)), null),
  view: input => withF64(input, (p, n) => {
    ok(X.ftw_view(w, p, n));
    const v = new Float64Array(out().buffer);
    const map = i => ({ fromX: v[i], fromY: v[i + 1], by: v[i + 2], m: [...v.subarray(i + 3, i + 7)],
                        scale: v[i + 7], toX: v[i + 8], toY: v[i + 9] });
    return { x: v[0], y: v[1], w: v[2], h: v[3], tw: v[4], th: v[5], k: v[6], width: v[7], height: v[8],
             edge: v[9], grab: v[10], least: v[11], toScreen: map(12), toStrip: map(22) };
  }),
  dngText: (words, localClock) =>
    withPut([JSON.stringify(words)], (p, n) => withInts(localClock, (c, k) =>
      (ok(X.ftw_dng_text(w, p, n, c, k)), JSON.parse(text())))),
  day: localClock => withInts(localClock, (c, k) => ok(X.ftw_day(w, c, k))),
  edgeSaid: (taskName, edgeResult) =>
    withPut([taskName, JSON.stringify(edgeResult)], (...a) => (ok(X.ftw_edge_said(w, ...a)), JSON.parse(text()))),
  calibrationSaid: (calibration, isEdgeRuleA) =>
    withPut([JSON.stringify(calibration)], (...a) => (ok(X.ftw_calibration_said(w, ...a, isEdgeRuleA ? 1 : 0)), text())),
  redetectSaid: r => withPut([JSON.stringify(r)], (...a) => (ok(X.ftw_redetect_said(w, ...a)), text())),
  focusmapBoot: (t, status) =>
    withPut([t || null, JSON.stringify(status ?? null)], (...a) =>
      (ok(X.ftw_focusmap_boot(w, ...a)), text())),
  holderDecideEnd: (choice, endText) =>
    withPut([choice, endText || ""], (...a) => (ok(X.ftw_holder_decide_end(w, ...a)), JSON.parse(text()))),
  microcodeStatus: t => withPut([t], (...a) => (ok(X.ftw_microcode_status(w, ...a)), JSON.parse(text()))),
  microcodeSent: (status, t) =>
    withPut([t], (p, n) => (ok(X.ftw_microcode_sent(w, status, p, n)), JSON.parse(text()))),
  microcodePicked: (image, name) =>
    withPut([image, name], (p, n, q) => (ok(X.ftw_microcode_picked(w, p, n, q)), JSON.parse(text()))),
  spoolEndsWhole: tail => withPut([tail], (p, n) => X.ftw_spool_ends_whole(w, p, n) === 1),
  libraryWords: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_words(w, ...a)), JSON.parse(text()))),
  libraryLook: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_look(w, ...a)), JSON.parse(text()))),
  libraryTiles: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_tiles(w, ...a)), JSON.parse(text()))),
  libraryCover: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_cover(w, ...a)), JSON.parse(text()))),
  libraryFrame: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_frame(w, ...a)), JSON.parse(text()))),
  libraryName: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_name(w, ...a)), JSON.parse(text()))),
  editorView: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_editor(w, ...a)), JSON.parse(text()))),
  editorFit: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_fit(w, ...a)), JSON.parse(text()))),
  editorCanvas: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_canvas(w, ...a)), JSON.parse(text()))),
  editorMerge: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_merge(w, ...a)), JSON.parse(text()))),
  planFrames: (spec) => withPut([JSON.stringify(spec)], (...a) => {
    const windows = ok(X.ftw_plan_frames(w, ...a));
    const t = text();
    return t ? { windows, text: t } : null;
  }),
  planDofs: (meta) => withPut([meta || null], (...a) => (ok(X.ftw_plan_dofs(w, ...a)), JSON.parse(text()))),
  planTask: (spec) => withPut([JSON.stringify(spec)], (...a) => (ok(X.ftw_plan_task(w, ...a)), JSON.parse(text()))),
  probeBand: (...n) => (ok(X.ftw_probe_band(w, ...n)), JSON.parse(text())),
  probeReplay: (sharp) => withPut([JSON.stringify(sharp)], (...a) => (ok(X.ftw_probe_replay(w, ...a)), null)),
  probeCheck: (bandScore, found) =>
    withPut([JSON.stringify(found)], (...a) =>
      (ok(X.ftw_probe_check(w, bandScore == null ? NaN : bandScore, ...a)), JSON.parse(text()))),
  probeStep: (taskJson) => withPut([taskJson], (...a) => (ok(X.ftw_probe_step(w, ...a)), JSON.parse(text()))),
  probeAnswer: (ppi, bin, centre, width, reference, lean, dof, what, isSinglePass) => {
    X.ftw_single_pass(w, isSinglePass ? 1 : 0);
    return withPut([what], (...a) => (ok(X.ftw_probe_answer(w, ppi, bin, centre, width, reference, lean, dof, ...a)),
      JSON.parse(text())));
  },
  frameNames: (prefix, n) => withPut([prefix], (...a) => (ok(X.ftw_frame_names(w, ...a, n)), JSON.parse(text()))),
  splitCut: (x, fw, cut, tapN, tapX, n) => (ok(X.ftw_split_cut(w, x, fw, cut, tapN, tapX, n)), JSON.parse(text())),
  scanNew: a => withPut([JSON.stringify(a)], (...p) => (ok(X.ftw_scan_new(w, ...p)), JSON.parse(text()))),
  scanChange: (frames, change) => withPut([JSON.stringify(frames), JSON.stringify(change)],
    (...p) => (ok(X.ftw_scan_change(w, ...p)), JSON.parse(text()))),
  scanDecode: frames => withPut([JSON.stringify(frames)], (...p) => (ok(X.ftw_scan_decode(w, ...p)), JSON.parse(text()))),
  scanOut: a => withPut([JSON.stringify(a)], (...p) => (ok(X.ftw_scan_out(w, ...p)), JSON.parse(text()))),
  printFrom: scan => withPut([JSON.stringify(scan)], (...p) => (ok(X.ftw_print_from(w, ...p)), null)),
  queue: (call, input) =>
    withPut([call, input], (...a) => (ok(X.ftw_queue(w, ...a)), JSON.parse(text()))),
  writer: (call, input) =>
    withPut([call, input], (...a) => (ok(X.ftw_writer(w, ...a)), JSON.parse(text()))),
  scanRules: (call, input) =>
    withPut([call, input], (...a) => (ok(X.ftw_scan_rules(w, ...a)), JSON.parse(text()))),
  window: (call, input) =>
    withPut([call, input], (...a) => (ok(X.ftw_window(w, ...a)), JSON.parse(text()))),
  libraryRules: (call, input) =>
    withPut([call, input], (...a) => (ok(X.ftw_library_rules(w, ...a)), JSON.parse(text()))),
  printRules: (call, input) =>
    withPut([call, input], (...a) => (ok(X.ftw_print_rules(w, ...a)), JSON.parse(text()))),
  logRead: bytes => withPut([bytes], (...a) => (ok(X.ftw_log_read(w, ...a)), text())),
  logIndex: bytes => withPut([bytes], (...a) => (ok(X.ftw_log_index(w, ...a)), JSON.parse(text()))),
  thumbPx: () => X.ftw_thumb_long_side_px(),
  printOpen: scan => withPut([JSON.stringify(scan)], (...p) => (ok(X.ftw_print_open(w, ...p)), JSON.parse(text()))),
  dmaxFresh: (calBytes, partHead, previewPx, takenDate, strip) =>
    withPut([calBytes, partHead, takenDate, strip || ""], (pc, nc, ph, nh, pt, nt, s) =>
      (ok(X.ftw_dmax_fresh(w, pc, nc, ph, nh, previewPx, pt, nt, s)), JSON.parse(text()))),
  whiteCheck: (calBytes, partHead) =>
    withPut([calBytes, partHead], (...p) => (ok(X.ftw_white_check(w, ...p)), text())),
  focusmapFound: (task, date) =>
    withPut([JSON.stringify(task)], (p, n) => (ok(X.ftw_focusmap_found(w, p, n, date)), text())),
  edgeJoinStrip: (strip) => withPut([strip], (p, n) => (ok(X.ftw_edge_join_strip(w, p, n)), text())),
};

const ANSWER_BYTES_TRANSFERRED_BY_OP = {
  previewPrint: r => [r.rgba], liveRows: r => [r.rgba], stripPrint: r => [r.rgba], lookPrint: r => [r.rgba],
  lookPrintBase: r => [r.rgba], lookScannedRows: r => [r.rows],
  jpegBegin: r => [r.jpg], jpegEnd: r => [r.jpg],
  renderBegin: r => [r.jpg], renderMeasure: r => [r.jpg], renderRows: r => [r.jpg], renderEnd: r => [r.jpg],
  dngBegin: r => [r.head],
  decodeTable: r => [r], darkOffsets: r => [r], previewDng: r => [r], dustRows: r => [r],
};
const transferListOf = (op, r) => (ANSWER_BYTES_TRANSFERRED_BY_OP[op] ? ANSWER_BYTES_TRANSFERRED_BY_OP[op](r).map(b => b.buffer) : []);
const HEAVY_OPS = new Set(["stripPrint", "streamFeed", "feed", "renderMeasure", "renderRows",
                       "sha256Update", "lookRows", "dustRows", "logRead", "logIndex"]);
const QUICK_OPS = new Set(["gpuState", "queue", "writer", "scanRules", "window", "libraryRules", "printRules", "thumbPx", "probeStep", "clicks", "tone", "rotate", "setName", "printGet", "printGetTone", "rotation",
                      "printText", "printState", "previewPrint", "previewPx",
                      "previewFrame", "previewDust", "previewDusted", "lookSet", "lookPrint", "lookPrintBase",
                      "view", "libraryWords", "editorView", "editorFit", "editorCanvas", "detail"]);
const waiting = [];
let running = false;
const yieldChannel = new MessageChannel();
let wake = null;
yieldChannel.port1.onmessage = () => wake();
const yieldToQueuedMessages = () => new Promise(y => { wake = y; yieldChannel.port2.postMessage(0); });
async function run() {
  if (running) return;
  running = true;
  while (waiting.length) {
    const { id, op, a } = waiting.shift();
    try {
      await ready;
      const r = await ops[op](...(a || []));
      self.postMessage({ id, r }, transferListOf(op, r));
    } catch (err) {
      self.postMessage({ id, err: String(err && err.message || err), detail: err && err.detail });
    }
    await yieldToQueuedMessages();
  }
  running = false;
}
self.onmessage = e => {
  let at = waiting.length;
  if (QUICK_OPS.has(e.data.op))
    while (at > 0 && HEAVY_OPS.has(waiting[at - 1].op)) at--;
  waiting.splice(at, 0, e.data);
  run();
};
