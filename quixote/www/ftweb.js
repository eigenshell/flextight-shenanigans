// SPDX-License-Identifier: GPL-2.0-or-later
// The page's worker: ftweb.wasm (quixote/engine, the engine in C) behind one
// message per call. Bytes in and out only; the work is the engine's.
// Message {id, op, a: [args]} -> {id, r} or {id, err}.
"use strict";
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
const ready = (async () => {
  const r = await WebAssembly.instantiateStreaming(fetch("ftweb.wasm"),
                                                   { wasi_snapshot_preview1: wasi });
  X = r.instance.exports;
  M = X.memory;
  if (X._initialize) X._initialize();
  w = X.ftw_new();
})();

// bytes (or a string) into the engine's heap; free with X.ftw_release
function put(b, z) {
  if (typeof b === "string") b = enc.encode(b);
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
// f(ptrs...) with each argument put in the heap, released after
function withPut(args, f) {
  const ps = args.map(a => (a == null ? 0 : put(a, typeof a === "string")));
  try {
    return f(...ps);
  } finally {
    ps.forEach(p => p && X.ftw_release(p));
  }
}
const load = fn => t => (withPut([t], p => ok(fn(w, p, enc.encode(t).length))), null);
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
function ints(n, f) {
  const p = X.ftw_alloc(n * 4);
  try {
    const k = f(p);
    return Array.from(new Int32Array(M.buffer, p, n)).slice(0, k < 0 ? 0 : Math.min(k, n));
  } finally {
    X.ftw_release(p);
  }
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

const ops = {
  emulsions: () => (ok(X.ftw_emulsions(w)), JSON.parse(text())),
  papers: () => (ok(X.ftw_papers(w)), JSON.parse(text())),
  // ppis -> [{ppi, mp, px, dmax}]
  resolutions(ppis) {
    const p = X.ftw_alloc(ppis.length * 8);
    try {
      new Float64Array(M.buffer, p, ppis.length).set(ppis);
      ok(X.ftw_resolutions(w, p, ppis.length));
      return JSON.parse(text());
    } finally {
      X.ftw_release(p);
    }
  },
  holders: () => (ok(X.ftw_holders(w)), JSON.parse(text())),
  lens: t => load(X.ftw_lens)(t),
  // this scanner's dmax.txt (text): the landing page's Dmax
  dmaxLoad: t => load(X.ftw_dmax_load)(t),
  // a fresh scan's .cal (bytes), .txt and today's date -> the new dmax.txt
  dmaxMeasure(cal, meta, taken) {
    return withPut([cal, meta, taken], (pc, pm, pt) =>
      (ok(X.ftw_dmax_measure(w, pc, cal.length, pm, enc.encode(meta).length,
                             pt, enc.encode(taken).length)), text()));
  },
  dof95: (scale, bin) => X.ftw_dof95(w, scale, bin),
  job: t => load(X.ftw_job_load)(t),
  planLoad: t => load(X.ftw_plan_load)(t),
  // sizes: one px per frame of the preview's job (0: skip); peeks: one
  // 0/1 per frame (a focus peek before its window)
  plan(sizes, peeks) {
    const p = X.ftw_alloc(sizes.length * 8);
    try {
      new Float64Array(M.buffer, p, sizes.length).set(sizes);
      const n = withInts(peeks, (pk) => ok(X.ftw_plan(w, p, pk, sizes.length)));
      ok(X.ftw_job_text(w));
      return { windows: n, text: text() };
    } finally {
      X.ftw_release(p);
    }
  },
  // the plan's text, else the base job's (strip.preview.job)
  jobText: () => (ok(X.ftw_job_text(w)), text()),
  jobJson: t => withPut([t || null], p => (ok(X.ftw_job_json(w, p, t ? enc.encode(t).length : 0)), JSON.parse(text()))),
  // a crop: box [x, y, w, h] in the preview's pixels -> the base job's text
  frameBox(f, box, meta) {
    const p = X.ftw_alloc(32);
    try {
      new Float64Array(M.buffer, p, 4).set(box);
      return withPut([meta || null], pm => (ok(X.ftw_frame_box(w, f, p, pm, meta ? enc.encode(meta).length : 0)), text()));
    } finally {
      X.ftw_release(p);
    }
  },
  // a drawn frame: box [x, y, w, h] in the preview's pixels (as frameBox)
  // -> {n, text}
  frameAdd(box, meta) {
    const p = X.ftw_alloc(32);
    try {
      new Float64Array(M.buffer, p, 4).set(box);
      return withPut([meta || null], pm => (ok(X.ftw_frame_add(w, p, pm, meta ? enc.encode(meta).length : 0)), JSON.parse(text())));
    } finally {
      X.ftw_release(p);
    }
  },
  // frame f split at preview px `at` along -> {n: [left, right], text}
  frameSplit(f, at, meta) {
    return withPut([meta || null], pm => (ok(X.ftw_frame_split(w, f, at, pm, meta ? enc.encode(meta).length : 0)), JSON.parse(text())));
  },
  // frame f merged with the next in strip order -> {n: [kept], text}
  frameMerge(f, meta) {
    return withPut([meta || null], pm => (ok(X.ftw_frame_merge(w, f, pm, meta ? enc.encode(meta).length : 0)), JSON.parse(text())));
  },
  // a snapshot's job text -> {n: [changed], text}
  framesSet: t => withPut([t], p => (ok(X.ftw_frames_set(w, p, enc.encode(t).length)), JSON.parse(text()))),
  // re-detect: the old job's user frames into the new detection
  framesRedetect(old, meta) {
    return withPut([old, meta || null], (po, pm) => (ok(X.ftw_frames_redetect(w, po, enc.encode(old).length, pm, meta ? enc.encode(meta).length : 0)), JSON.parse(text())));
  },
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
  name: f => (ok(X.ftw_print_name(w, f)), text()),
  setName: (f, n) => withPut([n], p => (ok(X.ftw_print_set_name(w, f, p)), null)),
  printText: () => (ok(X.ftw_print_text(w)), text()),
  // every frame of strip.print -> [{n, cmyd, rot, name}]
  printState: () => (ok(X.ftw_print_state(w)), JSON.parse(text())),
  // one window: its raw, .cal, .txt and .faul (or null) as bytes
  cut(raw, cal, meta, faul) {
    return withPut([raw, cal, faul, meta], (pr, pc, pf, pm) => {
      ok(X.ftw_cut(w, pr, raw.length, pc, cal.length, pf, faul ? faul.length : 0,
                   pm, meta.length, 0, 0));
      return JSON.parse(text());
    });
  },
  frames: () => ints(256, p => X.ftw_frames(w, p, 256)),
  // the preview's strip.raw, .cal, .txt and .faul (or null): its frames
  previewLoad(raw, cal, meta, faul) {
    return withPut([raw, cal, faul, meta], (pr, pc, pf, pm) =>
      ok(X.ftw_preview_load(w, pr, raw.length, pc, cal.length, pf,
                            faul ? faul.length : 0, pm, meta.length)));
  },
  measure: () => (ok(X.ftw_measure(w)), text()),
  display: (f, edge) => rgbaOf(X.ftw_display, f, edge),
  previewDisplay: (f, edge) => rgbaOf(X.ftw_preview_display, f, edge),
  previewPrint: (f, edge) => rgbaOf(X.ftw_preview_print, f, edge),
  previewPx: () => X.ftw_preview_px(),
  // the live bar: strip.raw.cal (bytes) and px first; then raw preview
  // lines (bytes, whole lines) -> {w, h, rgba}, the film as scanned
  liveBegin: (cal, px) => withPut([cal], p => (ok(X.ftw_live_begin(w, p, cal.length, px)), null)),
  liveRows(raw, px) {
    return withPut([raw], p => {
      const h = ok(X.ftw_live_rows(w, p, raw.length >> 1, px));
      return { w: px, h, rgba: out() };
    });
  },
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
  streamBegin(cal, meta, faul, slide) {
    return withPut([cal, faul, meta], (pc, pf, pm) =>
      (ok(X.ftw_stream_begin(w, pc, cal ? cal.length : 0, pf, faul ? faul.length : 0, pm,
                             enc.encode(meta).length, slide ? 1 : 0)), null));
  },
  streamFeed: raw => withPut([raw], p => (ok(X.ftw_stream_feed(w, p, raw.length)), JSON.parse(text()))),
  streamEnd: () => (ok(X.ftw_stream_end(w)), JSON.parse(text())),
  // a stream encoding's decode table (a HEADER's encoding=, e.g. "sqrt1"):
  // 256 samples, 2 bytes each little-endian, indexed by code
  decodeTable: name => withPut([name], p => (ok(X.ftw_decode_table(w, p)), out())),
  // the CAL lines' dark offsets (bytes, whole lines of perLine 16-bit
  // samples): 3 samples R, G, B, 2 bytes each little-endian; an 8-bit
  // sample s of channel c widens to offset[c] + table[s]
  darkOffsets: (cal, perLine) =>
    withPut([cal], p => (ok(X.ftw_dark_offsets(w, p, cal.length, perLine)), out())),
  // a job the page wrote (strip.job): its windows onto the stream's frames
  streamWindows: t => withPut([t], p => ok(X.ftw_stream_windows(w, p, enc.encode(t).length))),
  // the plan's windows as the queue's tasks (kind share; the focus
  // planned, spec 2026-11-25: the prior, a search where the frames peek)
  // -> [{task, name, keys, scale, step, n, source (offset|search),
  // bucket, scan, base, base_source, deviation, skipped, dof, frame?,
  // band?, width?, reference?, lean?}]
  tasks: (strip) =>
    withPut([strip], (ps) => (ok(X.ftw_tasks(w, ps)), JSON.parse(text()))),
  // a landed window's share keys by its frames (share px)
  shareKeys(frames, px) {
    const p = X.ftw_alloc(frames.length * 4);
    try {
      new Int32Array(M.buffer, p, frames.length).set(frames);
      return (ok(X.ftw_share_keys(w, p, frames.length, px)), text());
    } finally {
      X.ftw_release(p);
    }
  },
  // a focus search's crops: reset, then each crop (offset, raw, .cal,
  // .txt, .faul or null) scored by its grain -> {sharp}, or a score
  sweepReset: () => (X.ftw_sweep_reset(w), null),
  sweepAdd(offset, raw, cal, meta, faul) {
    return withPut([raw, cal, faul, meta], (pr, pc, pf, pm) =>
      (ok(X.ftw_sweep_add(w, offset, pr, raw.length, pc, cal.length, pf,
                          faul ? faul.length : 0, pm, meta.length)), JSON.parse(text())));
  },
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
  focusmapLoad: (t) =>
    withPut([t || null], (p) => ok(X.ftw_focusmap_load(w, p, t ? enc.encode(t).length : 0))),
  focusmapUnknown: () => (ok(X.ftw_focusmap_unknown(w)), JSON.parse(text())),
  focusmapUse: (holder) =>
    withPut([holder], (p) => (ok(X.ftw_focusmap_use(w, p)), null)),
  // a share sweep's or a passed check's peak as the holder + bucket's
  // offset -> its line to PUT
  focusmapOffset: (bucket, offset, date) => (ok(X.ftw_focusmap_offset(w, bucket, offset, date)), text()),
  // a search's result into the holder + bucket's history -> the peaks
  // line to PUT
  focusmapPeak: (bucket, offset, crops, miss, width, top, date) =>
    (ok(X.ftw_focusmap_peak(w, bucket, offset, crops, miss, width, top, date)), text()),
  // the strip's measured frames: load strip.focus's text; put a frame's
  // result -> the whole text to PUT
  focusStripLoad: (t) =>
    withPut([t || null], (p) => ok(X.ftw_focus_strip_load(w, p, t ? enc.encode(t).length : 0))),
  focusStripPut: (frame, band, bucket, offset, base, top) =>
    (ok(X.ftw_focus_strip_put(w, frame, band, bucket, offset, base, top)), text()),
  // the live edge check over one window's lines: begin (bucket, .cal,
  // .txt, its first line along in mm, the preview's .txt or null), raw
  // lines, end -> {blocks, low, high, strips}; join (new strip 0|1) ->
  // the edge line to PUT ("" none)
  edgeBegin(bucket, cal, meta, along, preview) {
    return withPut([cal, meta, preview || null], (pc, pm, pp) =>
      (ok(X.ftw_edge_begin(w, bucket, pc, cal.length, pm, enc.encode(meta).length, along, pp,
                           preview ? enc.encode(preview).length : 0)), null));
  },
  edgeLines: (raw) => withPut([raw], (p) => (ok(X.ftw_edge_lines(w, p, raw.length)), JSON.parse(text()))),
  edgeEnd: () => (ok(X.ftw_edge_end(w)), JSON.parse(text())),
  edgeJoin: (fresh) => (ok(X.ftw_edge_join(w, fresh ? 1 : 0)), text()),
  // calibration rule (b) at ppi x bin's bucket -> {bucket, cells, median, dof95, warn}
  focusCalibration: (ppi, bin) => (ok(X.ftw_focus_calibration(w, ppi, bin)), JSON.parse(text())),
  // the in-scan watch (advisory): a landed frame's band ratio -> {ratio};
  // a region of a window scan (raw lines from y0 only: the page slices
  // them) scored as a crop -> {sharp}
  bandRatio: (frame) => (ok(X.ftw_band_ratio(w, frame)), JSON.parse(text())),
  regionSharp(raw, cal, meta, faul, x0, nx, y0, ny) {
    return withPut([raw, cal, faul, meta], (pr, pc, pf, pm) =>
      (ok(X.ftw_region_sharpness(w, pr, raw.length, pc, cal.length, pf,
                                 faul ? faul.length : 0, pm, meta.length, x0, nx, y0, ny)),
       JSON.parse(text())));
  },
  jpeg: f =>(ok(X.ftw_jpeg(w, f)), { jpg: out(), text: cstr(X.ftw_text(w)) }),
  // the quick scan's JPEG while its window scans (decision 17), one
  // handle per frame, several open at once. begin: frame, the window's
  // .cal (bytes), .txt, .faul and defects (or null) -> {handle, jpg: its
  // first bytes}. lines: whole raw lines (bytes), every line from the
  // window's first, the same to every open handle -> {left: the frame's
  // rows still to come (0: end it), jpg: the bytes they made}. end ->
  // {jpg: the last bytes, text: the .jpg.txt}; abort lets a handle go.
  jpegBegin(frame, cal, meta, faul, defects) {
    return withPut([cal, meta, faul || null, defects || null], (pc, pm, pf, pd) => {
      const handle = ok(X.ftw_jpeg_begin(w, frame, pc, cal.length, pf, faul ? faul.length : 0,
                                         pm, enc.encode(meta).length, pd,
                                         defects ? enc.encode(defects).length : 0));
      return { handle, jpg: out() };
    });
  },
  jpegLines: (handle, raw) => withPut([raw], p => {
    const left = ok(X.ftw_jpeg_lines(w, handle, p, raw.length));
    return { left, jpg: out() };
  }),
  // the window's raw lines to the open DNG handles (dh) and JPEG
  // handles (jh), put in the heap once -> {dng: [{left, bytes} | {err}],
  // jpeg: [{left, jpg} | {err}]} in their orders (one handle's refusal
  // is its own): the page's writer, one chunk at a time
  feed: (dh, jh, raw) => withPut([raw], p => {
    const each = (hs, f, key) => hs.map(h => {
      try {
        const left = ok(f(w, h, p, raw.length));
        return { left, [key]: out() };
      } catch (e) {
        return { err: String(e && e.message || e) };
      }
    });
    return { dng: each(dh, X.ftw_dng_lines, "bytes"), jpeg: each(jh, X.ftw_jpeg_lines, "jpg") };
  }),
  // a frame's DNG while its window scans (one-scan-path spec rule 2):
  // frame, the window's .cal (bytes), .txt, .faul (or null), the
  // ImageDescription and DateTime -> {handle, head: the header's bytes,
  // box: [first row, first column, rows, columns]}; dngEnd checks the
  // last row came; dngAbort lets a handle go
  dngBegin(frame, cal, meta, faul, description, date) {
    return withPut([cal, meta, faul || null, description, date], (pc, pm, pf, pd, pt) => {
      const handle = ok(X.ftw_dng_begin(w, frame, pc, cal.length, pf, faul ? faul.length : 0,
                                        pm, enc.encode(meta).length, pd,
                                        enc.encode(description).length, pt,
                                        enc.encode(date).length));
      const head = out(),
        box = cstr(X.ftw_text(w)).match(/^box=(\d+) (\d+) (\d+) (\d+)/).slice(1).map(Number);
      return { handle, head, box };
    });
  },
  dngEnd: handle => (ok(X.ftw_dng_end(w, handle)), null),
  dngAbort: handle => (ok(X.ftw_dng_abort(w, handle)), null),
  jpegEnd: handle => (ok(X.ftw_jpeg_end(w, handle)), { jpg: out(), text: cstr(X.ftw_text(w)) }),
  jpegAbort: handle => (ok(X.ftw_jpeg_abort(w, handle)), null),
  zip: base => withPut([base], p => (ok(X.ftw_zip(w, p)), out())),
};

// one call at a time. A quick call (JUMP) goes ahead of the heavy calls
// (HEAVY) queued after the last other call; it never passes anything
// else, so calls that depend on each other keep their order. A heavy
// call already running is not stopped (wasm cannot be). Between calls
// the worker yields (a message to itself), so calls posted meanwhile are
// queued, and sorted, before the next one starts
const HEAVY = new Set(["cut", "measure", "bandRatio", "regionSharp", "stripPrint",
                       "streamFeed", "jpegLines", "feed"]);
const JUMP = new Set(["clicks", "rotate", "setName", "printGet", "rotation", "name",
                      "printText", "printState", "display", "previewPrint",
                      "previewDisplay", "previewPx"]);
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
      const r = ops[op](...(a || []));
      const t = r && (r.rgba || r.jpg || r.head || (r instanceof Uint8Array ? r : null));
      self.postMessage({ id, r }, t ? [t.buffer] : []);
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
