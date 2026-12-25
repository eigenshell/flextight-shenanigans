// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const FEED_LINES_PER_CALL = 400;
const PREVIEW_DUST_PPI = 525;
const OWN_LOOK_LONG_SIDE_PX = 2048;
const OWN_ROWS_PER_BAND = 256;
const CLICK_LIMIT = 20;
const CLICK_NAMES = ["C", "M", "Y", "D"];
const CLICK_TITLES = ["Cyan", "Magenta", "Yellow", "Density"];
const MODE_TITLES = { negative: "Colour negative", slide: "Slide", bw: "Black and white" };
const FIRST_FILM_FOR_MODE = { negative: "kodak-pro-image-100", slide: "fujichrome-velvia-100", bw: "kodak-t-max-100" };
const ENGINE_FILES_RELATIVE_URLS = ["importScripts(\"gpu.js\")", "importScripts(\"dust_wgsl.js\")", "fetch(\"ftweb.wasm\")"];

const $ = (id) => document.getElementById(id);

function start_engine_worker() {
  try {
    return new Worker("ftweb.js");
  } catch (refused) {
    return null;
  }
}

async function start_engine_worker_from_text() {
  const base = new URL(".", document.baseURI).href;
  let source = await (await fetch(base + "ftweb.js")).text();
  for (const relative of ENGINE_FILES_RELATIVE_URLS) {
    if (!source.includes(relative)) throw new Error("the engine's worker changed: " + relative + " is gone");
    source = source.replace(relative, relative.replace("(\"", "(\"" + base));
  }
  return new Worker(URL.createObjectURL(new Blob([source], { type: "text/javascript" })));
}

let engine_worker = null;
const engine_calls = new Map();
let engine_call_id = 0;

function ft(op, ...args) {
  return new Promise((resolve, reject) => {
    engine_calls.set(++engine_call_id, [resolve, reject]);
    engine_worker.postMessage({ id: engine_call_id, op, a: args });
  });
}
ft.t = (op, transfer, ...args) => ft(op, ...args);

async function open_engine() {
  engine_worker = start_engine_worker() || (await start_engine_worker_from_text());
  engine_worker.onmessage = (event) => {
    const call = engine_calls.get(event.data.id);
    engine_calls.delete(event.data.id);
    if (event.data.err != null) call[1](new Error(event.data.err));
    else call[0](event.data.r);
  };
  engine_worker.onerror = (event) => say("The engine did not start: " + (event.message || "the worker failed"), true);
}

const state = {
  emulsions: [],
  papers: [],
  mode: "negative",
  emulsion: FIRST_FILM_FOR_MODE.negative,
  paper: "",
  frame: 1,
  frames: [],
  clicks_by_frame: new Map(),
  strip: null,
  film: null,
  source: "test",
  own: null,
  cleaned_rows_by_frame: new Map(),
  dust_frame: 3,
  dust_tried_for: null,
};
let drawing = Promise.resolve();

function say(message, is_bad) {
  $("status").textContent = message;
  $("status").classList.toggle("bad", !!is_bad);
}
function say_dust(message, is_bad) {
  $("dust-status").textContent = message;
  $("dust-status").classList.toggle("bad", !!is_bad);
}
function say_own(message, is_bad) {
  $("own-status").textContent = message;
  $("own-status").classList.toggle("bad", !!is_bad);
}

function clicks_of(frame) {
  if (!state.clicks_by_frame.has(frame)) state.clicks_by_frame.set(frame, [0, 0, 0, 0]);
  return state.clicks_by_frame.get(frame);
}
const emulsion_by_id = (id) => state.emulsions.find((e) => e.id === id);
const papers_for_mode = (mode) => state.papers.filter((p) => p.modes.includes(mode));

function fill_film_picker() {
  const picker = $("film");
  picker.replaceChildren();
  for (const mode of Object.keys(MODE_TITLES)) {
    const group = document.createElement("optgroup");
    group.label = MODE_TITLES[mode];
    for (const e of state.emulsions.filter((x) => x.mode === mode)) {
      const option = document.createElement("option");
      option.value = e.id;
      option.textContent = e.name;
      group.appendChild(option);
    }
    if (group.children.length) picker.appendChild(group);
  }
  picker.value = state.emulsion;
}

function fill_paper_picker() {
  const picker = $("paper");
  const film = emulsion_by_id(state.emulsion);
  picker.replaceChildren();
  const own = document.createElement("option");
  own.value = "";
  own.textContent = "None";
  picker.appendChild(own);
  if (film && film.papers)
    for (const p of papers_for_mode(film.mode)) {
      const option = document.createElement("option");
      option.value = p.id;
      option.textContent = p.name;
      picker.appendChild(option);
    }
  if (![...picker.options].some((o) => o.value === state.paper)) state.paper = "";
  picker.value = state.paper;
  picker.disabled = !(film && film.papers);
}

function fill_frame_buttons() {
  const group = $("frames");
  group.replaceChildren();
  for (const frame of state.frames) {
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = "Frame " + frame;
    button.setAttribute("aria-pressed", frame === state.frame);
    button.onclick = () => select_frame(frame);
    group.appendChild(button);
  }
}

function select_frame(frame) {
  state.frame = frame;
  fill_frame_buttons();
  fill_click_controls();
  redraw();
}

function fill_click_controls() {
  const box = $("clicks");
  box.replaceChildren();
  const clicks = clicks_of(state.frame);
  CLICK_NAMES.forEach((name, index) => {
    const cell = document.createElement("div");
    cell.className = "click";
    const title = document.createElement("b");
    title.textContent = name;
    title.title = CLICK_TITLES[index];
    const up = document.createElement("button");
    up.type = "button";
    up.textContent = "+";
    up.setAttribute("aria-label", CLICK_TITLES[index] + " up");
    const value = document.createElement("output");
    value.textContent = String(clicks[index]);
    const down = document.createElement("button");
    down.type = "button";
    down.textContent = "−";
    down.setAttribute("aria-label", CLICK_TITLES[index] + " down");
    const change = (by) => {
      clicks[index] = Math.max(-CLICK_LIMIT, Math.min(CLICK_LIMIT, clicks[index] + by));
      value.textContent = String(clicks[index]);
      redraw();
    };
    up.onclick = () => change(1);
    down.onclick = () => change(-1);
    cell.append(title, up, value, down);
    box.appendChild(cell);
  });
}

const EXIF_ORIENTATION_TRANSFORMS = { 2: [-1, 0, 0, 1, 1, 0], 3: [-1, 0, 0, -1, 1, 1], 4: [1, 0, 0, -1, 0, 1],
  5: [0, 1, 1, 0, 0, 0], 6: [0, 1, -1, 0, 1, 0], 7: [0, -1, -1, 0, 1, 1], 8: [0, -1, 1, 0, 0, 1] };

function draw_rgba(canvas, print) {
  const pixels = new ImageData(new Uint8ClampedArray(print.rgba.buffer, print.rgba.byteOffset, print.rgba.length), print.w, print.h);
  const turn = EXIF_ORIENTATION_TRANSFORMS[print.orientation];
  if (!turn) {
    canvas.width = print.w;
    canvas.height = print.h;
    canvas.getContext("2d").putImageData(pixels, 0, 0);
    return;
  }
  const sideways = print.orientation >= 5;
  canvas.width = sideways ? print.h : print.w;
  canvas.height = sideways ? print.w : print.h;
  const stored = new OffscreenCanvas(print.w, print.h);
  stored.getContext("2d").putImageData(pixels, 0, 0);
  const context = canvas.getContext("2d");
  const [a, b, c, d, right, down] = turn;
  context.setTransform(a, b, c, d, right * canvas.width, down * canvas.height);
  context.drawImage(stored, 0, 0);
  context.setTransform(1, 0, 0, 1, 0, 0);
}

function long_edge_for(canvas_holder) {
  const width = canvas_holder.clientWidth || 600;
  return Math.max(160, Math.min(1600, Math.round(width * Math.min(devicePixelRatio || 1, 2))));
}

function draw_negative() {
  const canvas = $("negative");
  if (state.source !== "test" || !state.strip) {
    canvas.width = canvas.height = 0;
    canvas.closest(".card").hidden = true;
    return;
  }
  canvas.closest(".card").hidden = false;
  const frame = state.frames_found.find((f) => f.n === state.frame);
  if (!frame) return;
  const scale = 3;
  const width = Math.floor(frame.w / scale), height = Math.floor(frame.h / scale);
  const raw = new Uint16Array(state.strip.raw.buffer);
  const columns = state.strip.bytes_per_line / 6;
  const image = new ImageData(width, height);
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++) {
      const line = Math.min(Math.round(frame.x + x * scale), state.strip.raw.length / state.strip.bytes_per_line - 1);
      const column = Math.min(Math.round(frame.y + y * scale), columns - 1);
      const at = (line * columns + column) * 3, to = (y * width + x) * 4;
      for (let channel = 0; channel < 3; channel++) {
        const transmission = Math.max(0, (raw[at + channel] - STRIP_DARK_LEVEL) / (STRIP_WHITE_LEVEL - STRIP_DARK_LEVEL));
        image.data[to + channel] = Math.round(255 * Math.pow(Math.min(1, transmission), 1 / 2.2));
      }
      image.data[to + 3] = 255;
    }
  canvas.width = width;
  canvas.height = height;
  canvas.getContext("2d").putImageData(image, 0, 0);
}

function recipe_for_own(frame) {
  return { frame, emulsion: state.emulsion, paper: state.paper, cmyd: clicks_of(frame).slice(), tone: [0, 0, 0, 0], rotate: 0,
           edge: OWN_LOOK_LONG_SIDE_PX };
}

async function print_frame(frame, long_edge, with_dust_removed) {
  if (state.source === "own") {
    await ft("lookSet", recipe_for_own(frame));
    return ft("lookPrint", with_dust_removed ? 1 : 0, long_edge);
  }
  await ft("clicks", frame, clicks_of(frame));
  await ft("previewDust", frame, with_dust_removed ? state.cleaned_rows_by_frame.get(frame) : null);
  return ft("previewPrint", frame, long_edge);
}

async function draw_everything() {
  document.body.classList.add("busy");
  try {
    const print = await print_frame(state.frame, long_edge_for($("print-stage")), false);
    draw_rgba($("print"), print);
    draw_negative();
    const dust_frame = state.source === "own" ? state.frame : state.dust_frame;
    const pair_edge = long_edge_for($("before-stage"));
    draw_rgba($("before"), await print_frame(dust_frame, pair_edge, false));
    if (state.source === "own" ? state.own.cleaned : state.cleaned_rows_by_frame.has(dust_frame)) {
      draw_rgba($("after"), await print_frame(dust_frame, pair_edge, true));
      $("after").hidden = false;
      $("after-empty").hidden = true;
    } else {
      $("after").hidden = true;
      $("after-empty").hidden = false;
      const target = state.source === "own" ? state.own : state.strip;
      if (state.dust_tried_for !== target) {
        state.dust_tried_for = target;
        drawing = drawing.then(remove_dust);
      }
    }
    say(describe_source());
  } finally {
    document.body.classList.remove("busy");
  }
}

function describe_source() {
  const film = emulsion_by_id(state.emulsion), paper = state.papers.find((p) => p.id === state.paper);
  const where = state.source === "own" ? "Your DNG " + state.own.name : "The film strip";
  return where + " on " + (film ? film.name : state.emulsion) + (paper ? ", printed on " + paper.name : "") + ".";
}

function redraw() {
  drawing = drawing.then(draw_everything).catch((e) => say(e.message, true));
  return drawing;
}

async function start_print() {
  await ft("printNew", state.emulsion);
  for (const frame of state.frames_found) {
    const degrees = state.film.rotate[frame.n - 1];
    if (degrees) await ft("rotate", frame.n, degrees);
  }
}

async function stream_test_strip(mode) {
  if (!state.film) {
    say("Loading the film's frames…");
    state.film = await read_film_frames();
  }
  say("Making the " + MODE_TITLES[mode].toLowerCase() + " strip and reading it…");
  state.strip = make_strip(mode, state.film.photos, state.film.holder);
  state.cleaned_rows_by_frame.clear();
  await ft("streamBegin", state.strip.calibration, state.strip.meta, null, mode === "slide");
  const found = [];
  const chunk_bytes = FEED_LINES_PER_CALL * state.strip.bytes_per_line;
  for (let at = 0; at < state.strip.raw.length; at += chunk_bytes) {
    const answer = await ft("streamFeed", state.strip.raw.slice(at, Math.min(at + chunk_bytes, state.strip.raw.length)));
    found.push(...answer.frames);
  }
  found.push(...(await ft("streamEnd")).frames);
  if (!found.length) throw new Error("the engine found no frames on the film strip");
  state.frames_found = found;
  state.frames = found.map((f) => f.n);
  state.dust_frame = state.strip.frame_with_dust;
  if (!state.frames.includes(state.frame)) state.frame = state.frames[0];
  await start_print();
  if (state.paper) await ft("printPaper", state.paper);
  for (const frame of state.frames) await ft("detail", frame, { nr_sensor: 0, nr_chroma: 0 });
}

async function choose_film(id) {
  const film = emulsion_by_id(id);
  const mode_changed = film.mode !== state.mode;
  state.emulsion = id;
  fill_paper_picker();
  if (state.source === "test") {
    if (mode_changed) {
      state.mode = film.mode;
      await stream_test_strip(film.mode);
      fill_frame_buttons();
    } else {
      await ft("printEmulsion", id);
      await ft("printPaper", state.paper);
    }
  }
}

async function remove_dust() {
  try {
    if (state.source === "own") await remove_dust_from_own_frame();
    else await remove_dust_from_test_frame();
    say_dust("Dust removed" + (typeof dustGpuAdapterName === "string" && dustGpuAdapterName ? " on " + dustGpuAdapterName : "") + ".");
    await draw_everything();
  } catch (e) {
    say_dust(explain_dust_failure(e), true);
  }
}

function explain_dust_failure(error) {
  const reason = (error && error.message) || String(error);
  if (/WebGPU|GPU|graphics card/i.test(reason))
    return "Dust removal needs a graphics card this browser can use through WebGPU, and there is none here. " +
      "Chrome or Edge on a computer with a graphics card runs it. (" + reason + ")";
  return "Dust removal stopped: " + reason;
}

async function remove_dust_from_test_frame() {
  const frame = state.dust_frame;
  say_dust("Finding the dust on frame " + frame + "…");
  await ft("previewDust", frame, null);
  const rows = await ft("previewFrame", frame);
  const cleaner = await dustCleaner(rows.columns, rows.count, PREVIEW_DUST_PPI);
  try {
    const cleaned = await cleaner.pushCopyOf(rows.rows);
    await cleaner.end();
    state.cleaned_rows_by_frame.set(frame, cleaned);
  } finally {
    cleaner.free();
  }
}

async function remove_dust_from_own_frame() {
  say_dust("Finding the dust on frame " + state.frame + "…");
  const look = await ft("lookScannedRows");
  const row_bytes = look.columns * 6;
  const cleaner = await dustCleaner(look.columns, look.count, state.own.layout.lookPpi);
  await ft("lookRows", 1, null);
  try {
    for (let row = 0; row < look.count; row += OWN_ROWS_PER_BAND) {
      const band = look.rows.slice(row * row_bytes, Math.min(look.count, row + OWN_ROWS_PER_BAND) * row_bytes);
      const cleaned = await cleaner.pushCopyOf(band);
      if (cleaned.length) await ft("lookRows", 1, cleaned);
    }
    await cleaner.end();
    state.own.cleaned = true;
  } finally {
    cleaner.free();
  }
}

function explain_dng_refusal(error) {
  const reason = (error && error.message) || String(error);
  if (/^(dng|look):/.test(reason))
    return "Only DNGs from the VDS scan client open for now (" + reason + ")";
  return "The DNG did not open: " + reason;
}

async function read_dng_rows(file, layout) {
  const kept_rows = Math.ceil(layout.rows / layout.rowStep);
  const row_start = (kept) => layout.data + kept * layout.rowStep * layout.rowBytes;
  for (let kept = 0; kept < kept_rows; kept += OWN_ROWS_PER_BAND) {
    const count = Math.min(OWN_ROWS_PER_BAND, kept_rows - kept);
    const band = new Uint8Array(count * layout.rowBytes);
    if (layout.rowStep === 1) {
      band.set(new Uint8Array(await file.slice(row_start(kept), row_start(kept) + band.length).arrayBuffer()));
    } else {
      for (let k = 0; k < count; k++) {
        const bytes = await file.slice(row_start(kept + k), row_start(kept + k) + layout.rowBytes).arrayBuffer();
        band.set(new Uint8Array(bytes), k * layout.rowBytes);
      }
    }
    await ft("lookRows", 0, band);
  }
}

async function open_own_dng(file) {
  say_own("Reading " + file.name + "…");
  const head = new Uint8Array(await file.slice(0, await ft("dngHeadBytes")).arrayBuffer());
  const clicks = clicks_of(state.frame).slice();
  let layout;
  try {
    layout = await ft("look_lone_dng", recipe_for_own(state.frame), head, file.size);
    await read_dng_rows(file, layout);
  } catch (e) {
    await ft("lookEnd");
    if (state.source === "own") {
      await back_to_test_strip();
      await draw_everything();
    }
    throw new Error(explain_dng_refusal(e));
  }
  const name = layout.scan ? "from scan " + layout.scan + ", frame " + layout.frame : file.name;
  state.own = { name, layout, cleaned: false };
  state.source = "own";
  state.frames = [layout.frame];
  state.frame = layout.frame;
  state.clicks_by_frame.clear();
  state.clicks_by_frame.set(layout.frame, clicks);
  state.emulsion = layout.emulsion;
  $("film").value = state.emulsion;
  fill_paper_picker();
  fill_frame_buttons();
  fill_click_controls();
  $("own-back").hidden = false;
  say_own("Opened " + file.name + ".");
}

async function back_to_test_strip() {
  if (state.source === "own") await ft("lookEnd");
  state.source = "test";
  state.own = null;
  state.clicks_by_frame.clear();
  state.frames = state.frames_found.map((f) => f.n);
  state.frame = state.frames[0];
  state.emulsion = FIRST_FILM_FOR_MODE[state.mode] && emulsion_by_id(FIRST_FILM_FOR_MODE[state.mode]) ? FIRST_FILM_FOR_MODE[state.mode] : state.emulsion;
  state.paper = "";
  $("film").value = state.emulsion;
  fill_paper_picker();
  await start_print();
  fill_frame_buttons();
  fill_click_controls();
  $("own-back").hidden = true;
  $("own").value = "";
  say_own("");
}

function bind_controls() {
  $("film").onchange = () => {
    drawing = drawing.then(() => choose_film($("film").value)).then(draw_everything).catch((e) => say(e.message, true));
  };
  $("paper").onchange = () => {
    state.paper = $("paper").value;
    drawing = drawing.then(() => state.source === "test" ? ft("printPaper", state.paper) : null)
      .then(draw_everything).catch((e) => say(e.message, true));
  };
  $("reset").onclick = () => {
    state.clicks_by_frame.set(state.frame, [0, 0, 0, 0]);
    fill_click_controls();
    redraw();
  };
  $("own").onchange = () => {
    const file = $("own").files[0];
    if (!file) return;
    drawing = drawing.then(() => open_own_dng(file)).then(draw_everything)
      .catch((e) => say_own(e.message, true));
  };
  $("own-back").onclick = () => {
    drawing = drawing.then(back_to_test_strip).then(draw_everything).catch((e) => say(e.message, true));
  };
  let resize_timer_generation = 0;
  new ResizeObserver(() => {
    const generation = ++resize_timer_generation;
    requestAnimationFrame(() => {
      if (generation === resize_timer_generation && state.frames.length) redraw();
    });
  }).observe($("print-stage"));
}

async function start() {
  try {
    await open_engine();
    await ft("holdersLoad", await (await fetch("holders.json")).text());
    state.emulsions = await ft("emulsions");
    state.papers = await ft("papers");
    if (!emulsion_by_id(state.emulsion)) state.emulsion = state.emulsions[0].id;
    state.mode = emulsion_by_id(state.emulsion).mode;
    fill_film_picker();
    fill_paper_picker();
    await stream_test_strip(state.mode);
    fill_frame_buttons();
    fill_click_controls();
    bind_controls();
    $("film").disabled = false;
    await redraw();
  } catch (e) {
    say("The engine could not start here: " + ((e && e.message) || e), true);
  }
}

start();
