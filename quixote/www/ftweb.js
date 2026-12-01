// SPDX-License-Identifier: GPL-2.0-or-later
// The page's worker: ftweb.wasm (quixote/engine, the engine in C) behind one
// message per call. Bytes in and out only; the work is the engine's.
// Message {id, op, a: [args]} -> {id, r} or {id, err}.
"use strict";
// the GPU step (gpu.js); node's test driver runs this file without it
if (typeof importScripts === "function") importScripts("gpu.js");
let X, M, w;
const enc = new TextEncoder(), dec = new TextDecoder();
const u8 = () => new Uint8Array(M.buffer);
// libc's own WASI calls (stdio flushed at exit, the clock): stubbed
const wasi = {
  fd_write(fd, iov, n, nw) {
    const v = new DataView(M.buffer);
    let k = 0;
    for (let i = 0; i < n; i++) k += v.getUint32(iov + i * 8 + 4, true);
    v.setUint32(nw, k, true);
    return 0;
  },
  fd_close: () => 0,
  fd_seek: () => 70,
  clock_time_get(id, prec, out) {
    new DataView(M.buffer).setBigUint64(out, BigInt(Date.now()) * 1000000n, true);
    return 0;
  },
};
// The engine's GPU step (quixote/engine/qx_gpu.c: the noise reduction
// of every JPEG): the engine waits in it for the GPU (JSPI:
// WebAssembly.Suspending). Without a GPU it throws, saying why: the page
// needs one, there is no CPU copy.
async function openGpu() {
  if (typeof WebAssembly.Suspending !== "function") {
    return { error: "this browser cannot wait for the GPU in wasm (JSPI)" };
  }
  if (!self.QxGpu) return { error: "no GPU step (gpu.js) in this worker" };
  try {
    return await self.QxGpu.open();
  } catch (e) {
    return { error: "WebGPU: " + (e && e.message || e) };
  }
}
function gpuImports(opened) {
  return {
    reduce_noise: opened.gpu
      ? new WebAssembly.Suspending((pixels, width, height, settings) =>
          self.QxGpu.reduceNoise(opened.gpu, M, pixels, width, height, settings))
      : () => { throw new Error("the GPU is needed: " + opened.error); },
  };
}
// the engine calls that can reach the GPU step: they return a promise
const GPU_CALLS = ["ftw_jpeg_lines", "ftw_render_rows"];
const ready = (async () => {
  const opened = await openGpu();
  const r = await WebAssembly.instantiateStreaming(fetch("ftweb.wasm"),
    { wasi_snapshot_preview1: wasi, qx_gpu: gpuImports(opened) });
  X = { ...r.instance.exports };
  if (typeof WebAssembly.promising === "function") {
    for (const name of GPU_CALLS) X[name] = WebAssembly.promising(X[name]);
  }
  M = X.memory;
  if (X._initialize) X._initialize();
  w = X.ftw_new();
})();

// bytes into the engine's heap (z: NUL after them); free with
// X.ftw_release
function put(b, z) {
  const p = X.ftw_alloc(b.length + (z ? 1 : 0));
  u8().set(b, p);
  if (z) u8()[p + b.length] = 0;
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
const out = () => u8().slice(X.ftw_out(w), X.ftw_out(w) + X.ftw_out_len(w));
const text = () => dec.decode(out());
// f(pointer, length, ...): each argument (bytes, a string: UTF-8 with a
// NUL after it, not counted, or null: 0, 0) put in the heap, released
// after
function withPut(args, f) {
  const bs = args.map(a => (typeof a === "string" ? enc.encode(a) : a));
  const ps = bs.map((b, i) => (b == null ? 0 : put(b, typeof args[i] === "string")));
  try {
    return f(...ps.flatMap((p, i) => [p, bs[i] == null ? 0 : bs[i].length]));
  } finally {
    ps.forEach(p => p && X.ftw_release(p));
  }
}
// withPut for an f that waits (it reaches the GPU step): released once
// its promise settles
async function withPutWaiting(args, f) {
  const bs = args.map(a => (typeof a === "string" ? enc.encode(a) : a));
  const ps = bs.map((b, i) => (b == null ? 0 : put(b, typeof args[i] === "string")));
  try {
    return await f(...ps.flatMap((p, i) => [p, bs[i] == null ? 0 : bs[i].length]));
  } finally {
    ps.forEach(p => p && X.ftw_release(p));
  }
}
const load = fn => t => (withPut([t], (...a) => ok(fn(w, ...a))), null);
// f(pointer, count) with list (numbers, or null: 0, 0) as an Int32Array
// in the heap, released after
function withInts(list, f) {
  if (list == null || list.length === 0) return f(0, 0);
  const p = X.ftw_alloc(list.length * 4);
  try {
    new Int32Array(M.buffer, p, list.length).set(list);
    return f(p, list.length);
  } finally {
    X.ftw_release(p);
  }
}
// f(pointer, count) with list (numbers) as a Float64Array in the heap,
// released after
function withF64(list, f) {
  const p = X.ftw_alloc(list.length * 8);
  try {
    new Float64Array(M.buffer, p, list.length).set(list);
    return f(p, list.length);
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

// re-apply's own engine (the viewer's Render: renderBegin to renderEnd
// or renderAbort), so a scan open in the review keeps its print, job and
// proxy on w; 0: none
let rw = 0;
function rwFree() {
  if (rw) X.ftw_free(rw);
  rw = 0;
}
function rok(rc) {
  if (rc < 0) throw new Error(cstr(X.ftw_error(rw)));
  return rc;
}
const rout = () => u8().slice(X.ftw_out(rw), X.ftw_out(rw) + X.ftw_out_len(rw));
function rwNeed() {
  if (!rw) throw new Error("render: none begun");
}

// the library editor's own engine (lookBegin to lookEnd: one frame's DNG
// held smaller, printed again as its recipe changes), apart from the
// review's and a render's; 0: none
let lw = 0;
function lwFree() {
  if (lw) X.ftw_free(lw);
  lw = 0;
}
function lok(rc) {
  if (rc < 0) throw new Error(cstr(X.ftw_error(lw)));
  return rc;
}
function lwNeed() {
  if (!lw) throw new Error("look: none begun");
}
// the recipe {frame, stock, look ("" the stock's own print), cmyd,
// rotate} on the look's print
function lookRecipe(r) {
  withPut([r.stock], p => lok(X.ftw_print_new(lw, p)));
  withPut([r.look], p => lok(X.ftw_print_paper(lw, p)));
  lok(X.ftw_print_clicks(lw, r.frame, r.cmyd[0], r.cmyd[1], r.cmyd[2], r.cmyd[3]));
  lok(X.ftw_print_rotate(lw, r.frame, r.rotate));
}

// fn(w, frame, edge, &w, &h) -> {w, h, rgba}
function rgbaOf(fn, f, edge) {
  const p = X.ftw_alloc(8);
  try {
    ok(fn(w, f, edge, p, p + 4));
    const d = new Int32Array(M.buffer, p, 2);
    return { w: d[0], h: d[1], rgba: out() };
  } finally {
    X.ftw_release(p);
  }
}

// engine e's ftw_text (key=value lines of numbers) as an object
// (qx_fields): out is overwritten, so read it first
function fieldsOf(e) {
  if (X.ftw_text_fields(e) < 0) throw new Error(cstr(X.ftw_error(e)));
  return JSON.parse(dec.decode(u8().slice(X.ftw_out(e), X.ftw_out(e) + X.ftw_out_len(e))));
}

const ops = {
  // libft's version (scan.json's versions.libft)
  version: () => (ok(X.ftw_version(w)), text()),
  emulsions: () => (ok(X.ftw_emulsions(w)), JSON.parse(text())),
  papers: () => (ok(X.ftw_papers(w)), JSON.parse(text())),
  // ppis, why the Dmax is not measured ("" none) -> [{ppi, mp, px, dmax,
  // html, title}]: html and title the landing page's button's
  resolutions: (ppis, why) => withF64(ppis, (p, n) =>
    withPut([why || ""], (q, k) => (ok(X.ftw_resolution_buttons(w, p, n, q, k)), JSON.parse(text())))),
  holders: () => (ok(X.ftw_holders(w)), JSON.parse(text())),
  // the holder after a preview: the pick ("auto" or a type) and the
  // END record's holder_code ("" or null: not read) -> {type, code, note}
  holderDecide: (choice, code) =>
    withPut([choice, code || ""], (c, cn, k) => (ok(X.ftw_holder_decide(w, c, k)), JSON.parse(text()))),
  lens: t => load(X.ftw_lens)(t),
  // this scanner's dmax.txt (text): the landing page's Dmax
  dmaxLoad: t => load(X.ftw_dmax_load)(t),
  // a fresh scan's .cal (bytes), .txt and today's date -> the new dmax.txt
  dmaxMeasure: (cal, meta, taken) =>
    withPut([cal, meta, taken], (...a) => (ok(X.ftw_dmax_measure(w, ...a)), text())),
  job: t => load(X.ftw_job_load)(t),
  planLoad: t => load(X.ftw_plan_load)(t),
  // sizes: one px per frame of the preview's job (0: skip); peeks: one
  // 0/1 per frame (a focus peek before its window)
  plan: (sizes, peeks) => withF64(sizes, (p, n) => {
    const windows = withInts(peeks, (pk) => ok(X.ftw_plan(w, p, pk, n)));
    ok(X.ftw_job_text(w));
    return { windows, text: text() };
  }),
  // the plan's text, else the base job's (strip.preview.job)
  jobText: () => (ok(X.ftw_job_text(w)), text()),
  jobJson: t => withPut([t || null], (...a) => (ok(X.ftw_job_json(w, ...a)), JSON.parse(text()))),
  // a crop: box [x, y, w, h] in the preview's pixels -> the base job's text
  frameBox: (f, box, meta) => withF64(box, p =>
    withPut([meta || null], (...m) => (ok(X.ftw_frame_box(w, f, p, ...m)), text()))),
  // a drawn frame: box [x, y, w, h] in the preview's pixels (as frameBox)
  // -> {n, text}
  frameAdd: (box, meta) => withF64(box, p =>
    withPut([meta || null], (...m) => (ok(X.ftw_frame_add(w, p, ...m)), JSON.parse(text())))),
  // frame f split at preview px `at` along -> {n: [left, right], text}
  frameSplit: (f, at, meta) =>
    withPut([meta || null], (...m) => (ok(X.ftw_frame_split(w, f, at, ...m)), JSON.parse(text()))),
  // frame f merged with the next in strip order -> {n: [kept], text}
  frameMerge: (f, meta) =>
    withPut([meta || null], (...m) => (ok(X.ftw_frame_merge(w, f, ...m)), JSON.parse(text()))),
  // a snapshot's job text -> {n: [changed], text}
  framesSet: t => withPut([t], (...a) => (ok(X.ftw_frames_set(w, ...a)), JSON.parse(text()))),
  // re-detect: the old job's user frames into the new detection
  framesRedetect: (old, meta) =>
    withPut([old, meta || null], (...a) => (ok(X.ftw_frames_redetect(w, ...a)), JSON.parse(text()))),
  printLoad: t => load(X.ftw_print_load)(t),
  printNew: id => withPut([id], p => (ok(X.ftw_print_new(w, p)), null)),
  printEmulsion: id => withPut([id], p => ok(X.ftw_print_emulsion(w, p))),
  // "" = the emulsion's own print -> the paper's id
  printPaper: id => withPut([id], p => (ok(X.ftw_print_paper(w, p)), text())),
  // -> {emulsion, paper}
  printFilm: () => (ok(X.ftw_print_film(w)), JSON.parse(text())),
  printGet: f => ints(4, p => (ok(X.ftw_print_get(w, f, p)), 4)),
  clicks: (f, k) => (ok(X.ftw_print_clicks(w, f, k[0], k[1], k[2], k[3])), null),
  rotate: (f, deg) => (ok(X.ftw_print_rotate(w, f, deg)), null),
  rotation: f => ok(X.ftw_print_rotation(w, f)),
  setName: (f, n) => withPut([n], p => (ok(X.ftw_print_set_name(w, f, p)), null)),
  printText: () => (ok(X.ftw_print_text(w)), text()),
  // every frame of strip.print -> [{n, cmyd, rot, name}]
  printState: () => (ok(X.ftw_print_state(w)), JSON.parse(text())),
  previewPrint: (f, edge) => rgbaOf(X.ftw_preview_print, f, edge),
  previewPx: () => X.ftw_preview_px(),
  // dust removal on a preview frame (dust.js runs on the page): its
  // pixels as 16-bit RGB rows -> {rows (bytes), columns, count}; the
  // cleaned rows back (bytes; null: it prints as scanned again); 1 while
  // it prints cleaned, 0 not (a cut again drops the cleaned copy)
  previewFrame: f => {
    ok(X.ftw_preview_frame(w, f));
    const rows = out(), k = fieldsOf(w);
    return { rows, columns: k.columns, count: k.rows };
  },
  previewDust: (f, rows) => withPut([rows], (p, n) => (ok(X.ftw_preview_dust(w, f, p, n)), null)),
  previewDusted: f => ok(X.ftw_preview_dusted(w, f)),
  // frame f's noise reduction for its JPEGs begun after: d {nr_sensor,
  // nr_chroma} (scan.json frames[].detail; nr_sensor 0: none)
  detail: (f, d) => (ok(X.ftw_detail(w, f, d.nr_sensor, d.nr_chroma)), null),
  // the live bar: strip.raw.cal (bytes) and px first; then raw preview
  // lines (bytes, whole lines) -> {w, h, rgba}, the film as scanned
  liveBegin: (cal, px) => withPut([cal], (p, n) => (ok(X.ftw_live_begin(w, p, n, px)), null)),
  liveRows: (raw, px) => withPut([raw], (p, n) => {
    const h = ok(X.ftw_live_rows(w, p, n >> 1, px));
    return { w: px, h, rgba: out() };
  }),
  // the streamed strip printed with the whole strip's balance (every row
  // in so far), at most edge px along -> {w, h, rows: the stream rows
  // they stand for, rgba}
  stripPrint(edge) {
    const p = X.ftw_alloc(8);
    try {
      const rows = ok(X.ftw_strip_print(w, edge, p, p + 4));
      const d = new Int32Array(M.buffer, p, 2);
      return { w: d[0], h: d[1], rows, rgba: out() };
    } finally {
      X.ftw_release(p);
    }
  },
  // the streamed preview: strip.raw.cal, .txt, .faul (or null), slide ->
  // an empty base job; then whole raw lines (bytes) as they come and the
  // strip's end -> {lines, grid, frames: the frames newly sealed}
  streamBegin: (cal, meta, faul, slide) =>
    withPut([cal, faul, meta], (...a) => (ok(X.ftw_stream_begin(w, ...a, slide ? 1 : 0)), null)),
  streamFeed: raw => withPut([raw], (...a) => (ok(X.ftw_stream_feed(w, ...a)), JSON.parse(text()))),
  streamEnd: () => (ok(X.ftw_stream_end(w)), JSON.parse(text())),
  // a stream encoding's decode table (a HEADER's encoding=, e.g. "sqrt1"):
  // 256 samples, 2 bytes each little-endian, indexed by code
  decodeTable: name => withPut([name], p => (ok(X.ftw_decode_table(w, p)), out())),
  // the CAL lines' dark offsets (bytes, whole lines of perLine 16-bit
  // samples): 3 samples R, G, B, 2 bytes each little-endian; an 8-bit
  // sample s of channel c widens to offset[c] + table[s]
  darkOffsets: (cal, perLine) =>
    withPut([cal], (...a) => (ok(X.ftw_dark_offsets(w, ...a, perLine)), out())),
  // a job the page wrote (strip.job): its windows onto the stream's frames
  streamWindows: t => withPut([t], (...a) => ok(X.ftw_stream_windows(w, ...a))),
  // the strip's proxy (the balance's one source: made at streamEnd, or
  // now from a stopped preview's rows) as its DNG, with the
  // ImageDescription and DateTime ("" none) -> the file's bytes
  // (raw/strip.dng); proxyLoad: those bytes back as the strip's proxy
  // (recover, re-apply)
  stripProxy: (description, date) =>
    withPut([description, date], (...a) => (ok(X.ftw_strip_proxy(w, ...a)), out())),
  proxyLoad: dng => withPut([dng], (...a) => (ok(X.ftw_proxy_load(w, ...a)), null)),
  // the plan's windows as the queue's tasks (kind share; the focus
  // planned, spec 2026-11-25: the prior, a search where the frames peek)
  // -> [{task, name, keys, scale, step, n, source (offset|search),
  // bucket, scan, base, base_source, skipped, frame?, band?, width?,
  // reference?, typical?, lean?}]
  tasks: (strip) =>
    withPut([strip], (ps) => (ok(X.ftw_tasks(w, ps)), JSON.parse(text()))),
  // a landed window's share keys by its frames (share px)
  shareKeys: (frames, px) => withInts(frames, (p, n) => (ok(X.ftw_share_keys(w, p, n, px)), text())),
  // a focus search's crops: reset, then each crop (offset, raw, .cal,
  // .txt, .faul or null) scored by its grain -> {sharp}, or a score
  sweepReset: () => (X.ftw_sweep_reset(w), null),
  sweepAdd: (offset, raw, cal, meta, faul) =>
    withPut([raw, cal, faul, meta], (...a) => (ok(X.ftw_sweep_add(w, offset, ...a)), JSON.parse(text()))),
  sweepPoint: (offset, sharp) => (ok(X.ftw_sweep_point(w, offset, sharp)), JSON.parse(text())),
  // the focus search over the crops scored so far (ppi, bin, the prior,
  // the bucket's width, the band's reference, its typical in-focus
  // score, lean) -> {next} | {peak,
  // top, width, crops} | {none, edge}, with step and stats; rule 7 after
  // the window (its offset and its band's score) -> {peak, top, width,
  // off, dof, soft} | {none}
  searchDecide: (ppi, bin, centre, width, reference, typical, lean) =>
    (ok(X.ftw_search_decide(w, ppi, bin, centre, width, reference, typical, lean)),
     JSON.parse(text())),
  searchAfter: (ppi, bin, offset, score) =>
    (ok(X.ftw_search_after(w, ppi, bin, offset, score)), JSON.parse(text())),
  // the focus map: Sancho's text ("" or null: empty) -> its records; its
  // keys that are no holder type (old ids, unused); planning's holder type
  focusmapLoad: (t) => withPut([t || null], (...a) => ok(X.ftw_focusmap_load(w, ...a))),
  focusmapUnknown: () => (ok(X.ftw_focusmap_unknown(w)), JSON.parse(text())),
  focusmapUse: (holder) =>
    withPut([holder], (p) => (ok(X.ftw_focusmap_use(w, p)), null)),
  // a search's result into the holder + bucket's history -> the peaks
  // line to PUT
  focusmapPeak: (bucket, offset, crops, miss, width, top, date) =>
    (ok(X.ftw_focusmap_peak(w, bucket, offset, crops, miss, width, top, date)), text()),
  // the strip's measured frames: load the scan's focus text; put a frame's
  // result -> the whole text (scan.json's focus)
  focusStripLoad: (t) => withPut([t || null], (...a) => ok(X.ftw_focus_strip_load(w, ...a))),
  focusStripPut: (frame, band, bucket, offset, top) =>
    (ok(X.ftw_focus_strip_put(w, frame, band, bucket, offset, top)), text()),
  // the live edge check over one window's lines: begin (bucket, .cal,
  // .txt, its first line along in mm, the preview's .txt or null), raw
  // lines, end -> {blocks, low, high, strips}; join (new strip 0|1) ->
  // the edge line to PUT ("" none)
  edgeBegin: (bucket, cal, meta, along, preview) =>
    withPut([cal, meta, preview || null], (pc, nc, pm, nm, ...pp) =>
      (ok(X.ftw_edge_begin(w, bucket, pc, nc, pm, nm, along, ...pp)), null)),
  edgeLines: (raw) => withPut([raw], (...a) => (ok(X.ftw_edge_lines(w, ...a)), JSON.parse(text()))),
  edgeEnd: () => (ok(X.ftw_edge_end(w)), JSON.parse(text())),
  edgeJoin: (fresh) => (ok(X.ftw_edge_join(w, fresh ? 1 : 0)), text()),
  // calibration rule (b) at ppi x bin's bucket -> {bucket, results, median, dof95, warn}
  focusCalibration: (ppi, bin) => (ok(X.ftw_focus_calibration(w, ppi, bin)), JSON.parse(text())),
  // rule 7: columns x0..x0+nx of a window scan's band lines (the page
  // slices them) scored as a crop -> {sharp}
  regionSharp: (raw, cal, meta, faul, x0, nx) =>
    withPut([raw, cal, faul, meta], (...a) =>
      (ok(X.ftw_region_sharpness(w, ...a, x0, nx)), JSON.parse(text()))),
  // the quick scan's JPEG while its window scans (decision 17), one
  // handle per frame, several open at once. begin: frame, the window's
  // .cal (bytes), .txt, .faul and defects (or null), the thumb's long
  // edge in px (0 or absent: no thumb) -> {handle, jpg: its first
  // bytes}. lines: whole raw lines (bytes), every line from the window's
  // first, the same to every open handle -> {left: the frame's rows
  // still to come (0: end it), jpg: the bytes they made}. end -> {jpg:
  // the last bytes, thumb: the thumb's whole file (null: none), text:
  // the .jpg.txt}; abort lets a handle go.
  jpegBegin: (frame, cal, meta, faul, defects, thumb) =>
    withPut([cal, faul || null, meta, defects || null], (...a) =>
      ({ handle: ok(X.ftw_jpeg_begin(w, frame, ...a, thumb || 0)), jpg: out() })),
  jpegLines: (handle, raw) => withPutWaiting([raw], async (...a) =>
    ({ left: ok(await X.ftw_jpeg_lines(w, handle, ...a)), jpg: out() })),
  // the window's raw lines to the open DNG handles (dh) and JPEG
  // handles (jh), put in the heap once -> {dng: [{left, bytes} | {err}],
  // jpeg: [{left, jpg} | {err}]} in their orders (one handle's refusal
  // is its own): the page's writer, one chunk at a time
  // (a JPEG handle waits for the GPU step: one at a time)
  feed: (dh, jh, raw) => withPutWaiting([raw], async (p, n) => {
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
    return { dng: await each(dh, X.ftw_dng_lines, "bytes"),
             jpeg: await each(jh, X.ftw_jpeg_lines, "jpg") };
  }),
  // a frame's DNG while its window scans (one-scan-path spec rule 2):
  // frame, the window's .cal (bytes), .txt, .faul (or null), the
  // ImageDescription and DateTime -> {handle, head: the header's bytes,
  // box: [first row, first column, rows, columns]}; dngEnd checks the
  // last row came -> {sha256, bytes}: the whole file's digest and size
  // (every byte the handle gave); dngAbort lets a handle go
  dngBegin: (frame, cal, meta, faul, description, date) =>
    withPut([cal, faul || null, meta, description, date], (...a) => {
      const handle = ok(X.ftw_dng_begin(w, frame, ...a));
      const head = out(),
        box = fieldsOf(w).box;
      return { handle, head, box };
    }),
  dngEnd: handle => (ok(X.ftw_dng_end(w, handle)), JSON.parse(text())),
  dngAbort: handle => (ok(X.ftw_dng_abort(w, handle)), null),
  jpegEnd: handle => {
    const k = ok(X.ftw_jpeg_end(w, handle)), o = out();
    return { jpg: o.slice(0, k), thumb: o.length > k ? o.slice(k) : null, text: cstr(X.ftw_text(w)) };
  },
  jpegAbort: handle => (ok(X.ftw_jpeg_abort(w, handle)), null),
  // a file's SHA-256 a piece at a time (the viewer's check of a raw
  // before a render): begin, each piece (bytes), end -> {sha256, bytes}
  sha256Begin: () => (ok(X.ftw_sha256_begin(w)), null),
  sha256Update: b => withPut([b], (...a) => (ok(X.ftw_sha256_update(w, ...a)), null)),
  sha256End: () => (ok(X.ftw_sha256_end(w)), JSON.parse(text())),
  // re-apply (the viewer's Render, ftw_render_*): one frame's JPEG and
  // thumb made again from its DNG on an engine of its own, one at a time.
  // begin: the recipe {frame, stock, look ("" the stock's own print),
  // cmyd, rotate, job (the scan's job text, or null), thumb (the thumb's
  // long edge)}, the strip's proxy (raw/strip.dng's bytes), the DNG's
  // first bytes (its header: the first 256 KiB) and its size -> {jpg
  // (none yet), rows, columns, data: the first row's offset in the file,
  // rowBytes}; measure: the DNG's whole rows once (bytes, from data on, a
  // band at a time) into the frame's own balance -> {left, jpg: at the
  // last, the JPEG's first bytes}; rows: the same rows again -> {left:
  // the rows still to come, jpg}; end -> {jpg: the last bytes, thumb,
  // text}; abort lets it go
  renderBegin: (r, proxy, head, size) => {
    rwFree();
    rw = X.ftw_new();
    try {
      withPut([r.stock], p => rok(X.ftw_print_new(rw, p)));
      withPut([r.look], p => rok(X.ftw_print_paper(rw, p)));
      rok(X.ftw_print_clicks(rw, r.frame, r.cmyd[0], r.cmyd[1], r.cmyd[2], r.cmyd[3]));
      rok(X.ftw_print_rotate(rw, r.frame, r.rotate));
      if (r.detail) rok(X.ftw_detail(rw, r.frame, r.detail.nr_sensor, r.detail.nr_chroma));
      if (r.job) withPut([r.job], (p, n) => rok(X.ftw_job_load(rw, p, n)));
      withPut([proxy], (p, n) => rok(X.ftw_proxy_load(rw, p, n)));
      withPut([head], (p, n) => rok(X.ftw_render_begin(rw, r.frame, p, n, size, r.thumb || 0)));
      const jpg = rout(), k = fieldsOf(rw);
      return { jpg, rows: k.rows, columns: k.columns, data: k.data, rowBytes: k.row_bytes };
    } catch (e) {
      rwFree();
      throw e;
    }
  },
  renderMeasure: rows => {
    rwNeed();
    return withPut([rows], (p, n) => ({ left: rok(X.ftw_render_measure(rw, p, n)), jpg: rout() }));
  },
  renderRows: rows => {
    rwNeed();
    return withPutWaiting([rows], async (p, n) =>
      ({ left: rok(await X.ftw_render_rows(rw, p, n)), jpg: rout() }));
  },
  renderEnd: () => {
    rwNeed();
    try {
      const k = rok(X.ftw_render_end(rw)), o = rout();
      return { jpg: o.slice(0, k), thumb: o.length > k ? o.slice(k) : null, text: cstr(X.ftw_text(rw)) };
    } finally {
      rwFree();
    }
  },
  renderAbort: () => (rwFree(), null),
  // the library's editor: begin as renderBegin (the recipe {frame, stock,
  // look, cmyd, rotate, job, edge: the look's long side at most}, the
  // proxy, the DNG's head and size) -> {rows, columns, data, rowBytes,
  // width, height: the look's}; rows: the DNG's next whole rows into the
  // look as scanned (cleaned 0) or with the dust off (1, dust.js's rows)
  // -> the rows still to come; set: the recipe again (stock, look,
  // cmyd, rotate); print: a copy at edge px at most -> {w, h, rgba: the
  // rows as the DNG stores them, orientation: the EXIF orientation that
  // shows them turned}
  lookBegin: (r, proxy, head, size) => {
    lwFree();
    lw = X.ftw_new();
    try {
      lookRecipe(r);
      if (r.job) withPut([r.job], (p, n) => lok(X.ftw_job_load(lw, p, n)));
      withPut([proxy], (p, n) => lok(X.ftw_proxy_load(lw, p, n)));
      withPut([head], (p, n) => lok(X.ftw_look_begin(lw, r.frame, p, n, size, r.edge)));
      const k = fieldsOf(lw);
      return { rows: k.rows, columns: k.columns, data: k.data, rowBytes: k.row_bytes,
               width: k.width, height: k.height };
    } catch (e) {
      lwFree();
      throw e;
    }
  },
  lookSet: r => (lwNeed(), lookRecipe(r), null),
  lookRows: (cleaned, rows) =>
    (lwNeed(), withPut([rows], (p, n) => lok(X.ftw_look_rows(lw, cleaned ? 1 : 0, p, n)))),
  lookPrint: (cleaned, edge) => {
    lwNeed();
    const p = X.ftw_alloc(8);
    try {
      lok(X.ftw_look_print(lw, cleaned ? 1 : 0, edge, p, p + 4));
      // the sizes and pixels read before fieldsOf (its out, and the heap
      // it may grow)
      const d = new Int32Array(M.buffer, p, 2), width = d[0], height = d[1],
        rgba = u8().slice(X.ftw_out(lw), X.ftw_out(lw) + X.ftw_out_len(lw)),
        o = fieldsOf(lw).orientation;
      return { w: width, h: height, orientation: o === undefined ? 1 : o, rgba };
    } finally {
      X.ftw_release(p);
    }
  },
  lookEnd: () => (lwFree(), null),
  // the picked MICROCOD.3XX (bytes) checked as Sancho checks it ->
  // {result: ok|size|unknown, size, sha256, entry: {sha256, version,
  // models} | null}
  microcodeCheck: image =>
    withPut([image], p => (ok(X.ftw_microcode_check(w, p, image.length)), JSON.parse(text()))),
  // a scan.json's text as found -> {state, why, scan} (library.js)
  scanState: t => withPut([t], (...a) => (ok(X.ftw_scan_state(w, ...a)), JSON.parse(text()))),
  // a scan record's JSON text -> "" when it fits v4, else what does not
  scanCheck: t => withPut([t], (...a) => (ok(X.ftw_scan_check(w, ...a)), text())),
  // a job text the user's edits built (a user frame, a number retired)?
  jobIsStructural: t => withPut([t], (...a) => X.ftw_job_is_structural(w, ...a) === 1),
  // two job texts -> the numbers of the frames they differ in
  jobChanged: (was, now) =>
    withPut([was, now], (...a) => (ok(X.ftw_job_changed(w, ...a)), JSON.parse(text()))),
  // a job text with the page's peeks: pairs [frame, 0/1, ...], the
  // default (0/1) for every other frame -> the text
  jobWithPeeks: (t, pairs, dflt) => withPut([t], (p, n) => withInts(pairs, (q, k) =>
    (ok(X.ftw_job_with_peeks(w, p, n, q, k >> 1, dflt)), text()))),
  // a library.json's text -> {state: library|newer|broken, why, schema};
  // a new library's library.json -> its text (library.js)
  libraryState: t => withPut([t], (...a) => (ok(X.ftw_library_state(w, ...a)), JSON.parse(text()))),
  libraryNew: () => (ok(X.ftw_library_new(w)), text()),
  // the review's keyboard presets -> {presets, keys, ctrl, hint, rows}
  keymaps: () => (ok(X.ftw_keymaps(w)), JSON.parse(text())),
  // dust.bin's bytes -> {widths, shapes, at, kernels, k0, ellipse, data:
  // the packed weights (Float32Array)}, or the refusal (dust.js)
  dustModel: bytes => withPut([bytes], (p, n) => {
    ok(X.ftw_dust_model(w, p, n, 0));
    const layout = JSON.parse(text());
    ok(X.ftw_dust_model(w, p, n, 1));
    const floats = out();
    return { ...layout, data: new Float32Array(floats.buffer, floats.byteOffset, floats.length >> 2) };
  }),
  // the review's large view: its 13 inputs (review_big.js viewIn) -> {x, y,
  // w, h, tw, th, k, width, height, edge, grab, least, toScreen,
  // toStrip}; a map {fromX, fromY, by, m: [4], scale, toX, toY}
  view: input => withF64(input, (p, n) => {
    ok(X.ftw_view(w, p, n));
    const v = new Float64Array(out().buffer);
    const map = i => ({ fromX: v[i], fromY: v[i + 1], by: v[i + 2], m: [...v.subarray(i + 3, i + 7)],
                        scale: v[i + 7], toX: v[i + 8], toY: v[i + 9] });
    return { x: v[0], y: v[1], w: v[2], h: v[3], tw: v[4], th: v[5], k: v[6], width: v[7], height: v[8],
             edge: v[9], grab: v[10], least: v[11], toScreen: map(12), toStrip: map(22) };
  }),
  // the page's words from the engine's results (qx_texts.c). clock: the
  // page's local time [year, month, day, hours, minutes, seconds].
  // dngText: words {holder, ppi, bin, scan, emulsion, frame | proxy} ->
  // {description, date} (a DNG's ImageDescription, DateTime); day -> YYYYMMDD
  dngText: (words, clock) =>
    withPut([JSON.stringify(words)], (p, n) => withInts(clock, (c, k) =>
      (ok(X.ftw_dng_text(w, p, n, c, k)), JSON.parse(text())))),
  day: clock => withInts(clock, (c, k) => ok(X.ftw_day(w, c, k))),
  // an edgeLines / edgeEnd result for the task named what -> {said: the
  // warnings, marks: the strip's marks}
  edgeSaid: (what, r) =>
    withPut([what, JSON.stringify(r)], (...a) => (ok(X.ftw_edge_said(w, ...a)), JSON.parse(text()))),
  // a focusCalibration result (edge: rule a) -> the warning ("" none)
  calibrationSaid: (c, edge) =>
    withPut([JSON.stringify(c)], (...a) => (ok(X.ftw_calibration_said(w, ...a, edge ? 1 : 0)), text())),
  // a framesRedetect result -> the note ("" none)
  redetectSaid: r => withPut([JSON.stringify(r)], (...a) => (ok(X.ftw_redetect_said(w, ...a)), text())),
  // Sancho's focus map ("" or null: empty; unreadable: empty, said) and
  // its status (null: none) loaded -> the warning ("" none)
  focusmapBoot: (t, status) =>
    withPut([t || null, JSON.stringify(status ?? null)], (...a) =>
      (ok(X.ftw_focusmap_boot(w, ...a)), text())),
  // holderDecide with the code the END record's text names -> {type,
  // code, note}, null when it names none
  holderDecideEnd: (choice, end) =>
    withPut([choice, end || ""], (...a) => (ok(X.ftw_holder_decide_end(w, ...a)), JSON.parse(text()))),
  // dust removal on a frame of columns x rows pixels at ppi, for the
  // network's widths (dustModel's) -> its plan (qx_dust_plan.h, dust.js);
  // without widths: null when the frame is taken; else the refusal
  dustPlan: (columns, rows, ppi, widths) => withInts(widths, (p, n) =>
    (ok(X.ftw_dust_plan(w, columns, rows, ppi, p, n)), n ? JSON.parse(text()) : null)),
  // update.js's view (qx_words): Sancho's update status (its JSON text)
  // and the version it runs when another than the page's ("" none) ->
  // {notice, running, channel, state, size, changelog, moving, max,
  // value, install, can_install, settled, active, why: {away, idle, busy}}
  updateView: (status, running) =>
    withPut([status, running], (s, n, r) => (ok(X.ftw_update_view(w, s, n, r)), JSON.parse(text()))),
  // microcode.js's words (qx_words): GET /setup/microcode's answer (JSON
  // text) -> {needed, outcome, failed_retry, failed_pick, step, version,
  // replace}; a POST's status and answer -> {accepted, refusal,
  // uploading, stored, runs}; a picked file (bytes) and its name, checked
  // as microcodeCheck does -> {result, refusal}
  microcodeStatus: t => withPut([t], (...a) => (ok(X.ftw_microcode_status(w, ...a)), JSON.parse(text()))),
  microcodeSent: (status, t) =>
    withPut([t], (p, n) => (ok(X.ftw_microcode_sent(w, status, p, n)), JSON.parse(text()))),
  microcodePicked: (image, name) =>
    withPut([image, name], (p, n, q) => (ok(X.ftw_microcode_picked(w, p, n, q)), JSON.parse(text()))),
  // a spool's last bytes -> whether its last record is crop 0's END
  // (stream.js's SD.wholes; qx_spool)
  spoolEndsWhole: tail => withPut([tail], (p, n) => X.ftw_spool_ends_whole(w, p, n) === 1),
  // the library as the page shows it (qx_library_view.h says each one's
  // object in and out): card C's and the viewer's words (output.js,
  // viewer.js); a scan folder against its scan.json, a new scan's id
  // (library.js); a scan's tiles, a frame's checks before a render or an
  // edit (viewer.js); the editor's panel, fit, canvases and save
  // (editor.js)
  libraryWords: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_words(w, ...a)), JSON.parse(text()))),
  libraryLook: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_look(w, ...a)), JSON.parse(text()))),
  libraryTiles: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_tiles(w, ...a)), JSON.parse(text()))),
  libraryFrame: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_frame(w, ...a)), JSON.parse(text()))),
  libraryName: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_name(w, ...a)), JSON.parse(text()))),
  editorView: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_editor(w, ...a)), JSON.parse(text()))),
  editorFit: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_fit(w, ...a)), JSON.parse(text()))),
  editorCanvas: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_canvas(w, ...a)), JSON.parse(text()))),
  editorMerge: o => withPut([JSON.stringify(o)], (...a) => (ok(X.ftw_library_view_merge(w, ...a)), JSON.parse(text()))),
  // the review's planning (qx_plan.c). planFrames: the plan from the
  // page's frames ({frames, planned, some, ppi, scan_ppi, px, peek,
  // peek_on}) -> {windows, text}, or null (some asked, none planned);
  // planDofs (the preview's .txt) -> {n: the frame's DOF95} of the
  // frames in a window; planTask ({task, open, wins, rescan, dofs,
  // asked}) -> null (not posted) | {record, say, focus, full}
  planFrames: (spec) => withPut([JSON.stringify(spec)], (...a) => {
    const windows = ok(X.ftw_plan_frames(w, ...a));
    const t = text();
    return t ? { windows, text: t } : null;
  }),
  planDofs: (meta) => withPut([meta || null], (...a) => (ok(X.ftw_plan_dofs(w, ...a)), JSON.parse(text()))),
  planTask: (spec) => withPut([JSON.stringify(spec)], (...a) => (ok(X.ftw_plan_task(w, ...a)), JSON.parse(text()))),
  // a window's crop band: the window's ppi, bin, x, y and the crop's x,
  // y, w, h (um) -> {y0, ny, x0, nx} (its lines, a margin each side, and
  // pixels)
  searchBand: (...n) => (ok(X.ftw_search_band(w, ...n)), JSON.parse(text())),
  // the crops so far ([[offset, score | null]]) into the sweep, anew
  sweepReplay: (sharp) => withPut([JSON.stringify(sharp)], (...a) => (ok(X.ftw_sweep_replay(w, ...a)), null)),
  // rule 7 after the window: the crops replayed, the band's score (null:
  // none) against the search's result found -> {say, peak, top, width,
  // crops} (found's when the band does not match the crops)
  searchCheck: (ppi, bin, score, sharp, found, what) =>
    withPut([JSON.stringify(sharp), JSON.stringify(found), what], (...a) =>
      (ok(X.ftw_search_check(w, ppi, bin, score == null ? NaN : score, ...a)), JSON.parse(text()))),
  // searchDecide's answer with its window's DOF95 and what (the frames,
  // as said) -> searchDecide's, a peak with {offset, half, focus, say},
  // none with {say}
  searchAnswer: (ppi, bin, centre, width, reference, typical, lean, dof, what) =>
    withPut([what], (...a) => (ok(X.ftw_search_answer(w, ppi, bin, centre, width, reference, typical, lean, dof, ...a)),
      JSON.parse(text()))),
  // a frame's file bases in the order tried -> {names, full}
  frameNames: (n) => (ok(X.ftw_frame_names(w, n)), JSON.parse(text())),
  // where a frame (x, w) splits: the hover's line, the last tap's (its
  // frame and x; NaN none) -> the line
  splitCut: (x, fw, cut, tapN, tapX, n) => (ok(X.ftw_split_cut(w, x, fw, cut, tapN, tapX, n)), JSON.parse(text())),
  // the open scan's record (qx_scan_record.c, review.js): a new scan's
  // from the landing's choices; its frames after a change ({op, ...}) ->
  // {frames, gone, film, stock, look}; the page's maps read back from
  // its frames; a frame's JPEG record; the print set from the record
  scanNew: a => withPut([JSON.stringify(a)], (...p) => (ok(X.ftw_scan_new(w, ...p)), JSON.parse(text()))),
  scanChange: (frames, change) => withPut([JSON.stringify(frames), JSON.stringify(change)],
    (...p) => (ok(X.ftw_scan_change(w, ...p)), JSON.parse(text()))),
  scanDecode: frames => withPut([JSON.stringify(frames)], (...p) => (ok(X.ftw_scan_decode(w, ...p)), JSON.parse(text()))),
  scanOut: a => withPut([JSON.stringify(a)], (...p) => (ok(X.ftw_scan_out(w, ...p)), JSON.parse(text()))),
  printFrom: scan => withPut([JSON.stringify(scan)], (...p) => (ok(X.ftw_print_from(w, ...p)), null)),
  // the review's queue (qx_queue.c): a call's name and its input's JSON
  // text -> its answer (review.js; a quick call, JUMP)
  queue: (call, input) =>
    withPut([call, input], (...a) => (ok(X.ftw_queue(w, ...a)), JSON.parse(text()))),
};

// one call at a time. A quick call (JUMP) goes ahead of the heavy calls
// (HEAVY) queued after the last other call; it never passes anything
// else, so calls that depend on each other keep their order. A heavy
// call already running is not stopped (wasm cannot be). Between calls
// the worker yields (a message to itself), so calls posted meanwhile are
// queued, and sorted, before the next one starts
const HEAVY = new Set(["stripPrint", "streamFeed", "jpegLines", "feed", "renderMeasure", "renderRows",
                       "sha256Update", "lookRows"]);
const JUMP = new Set(["queue", "clicks", "rotate", "setName", "printGet", "rotation",
                      "printText", "printState", "previewPrint", "previewPx",
                      "previewFrame", "previewDust", "previewDusted", "lookSet", "lookPrint",
                      "view", "libraryWords", "editorView", "editorFit", "editorCanvas"]);
const waiting = [];
let running = false;
async function run() {
  if (running) return;
  running = true;
  // the yield's channel, closed when the queue is empty (an open port
  // would keep node's test driver alive)
  const ch = new MessageChannel();
  let wake = null;
  ch.port1.onmessage = () => wake();
  const tick = () => new Promise(y => { wake = y; ch.port2.postMessage(0); });
  while (waiting.length) {
    const { id, op, a } = waiting.shift();
    try {
      await ready;
      const r = await ops[op](...(a || []));
      const t = r && (r.rgba || r.jpg || r.head || (r instanceof Uint8Array ? r : null));
      // (bytes only: an answer's jpg may be a file's name, libraryFrame)
      self.postMessage({ id, r }, ArrayBuffer.isView(t) ? [t.buffer] : []);
    } catch (err) {
      self.postMessage({ id, err: String(err && err.message || err) });
    }
    await tick();
  }
  ch.port1.close();
  running = false;
}
self.onmessage = e => {
  let at = waiting.length;
  if (JUMP.has(e.data.op))
    while (at > 0 && HEAVY.has(waiting[at - 1].op)) at--;
  waiting.splice(at, 0, e.data);
  run();
};
