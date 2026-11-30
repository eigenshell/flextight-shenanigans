// SPDX-License-Identifier: GPL-2.0-or-later
// The library's viewer (#lib; library spec "Viewer", plan C2): every scan
// in the library (library.js), newest first, each frame as its thumb
// (out/thumbs/). Browsing reads scan.json and the thumbs only, never a
// raw: a raw's size comes from the folder's listing (libScans). Each
// frame says where it stands:
//   rendered      its JPEG and thumb are there, made with the scan's recipe
//   not rendered  no JPEG (the scan's JPEG box was off, or out/ deleted)
//   out of date   its JPEG was made with another recipe (the stock, the
//                 look, the clicks, the turn, its dust removal or noise
//                 reduction changed since)
//   raw missing   scan.json names a raw that is not in the folder
//   raw changed   the raw is not the size scan.json recorded
//   not scanned   no raw yet (pending, skipped or failed)
// Render (a click, one frame at a time, never on its own): the raw read
// once, a band of VW_BAND_ROWS rows at a time (nothing larger than one
// frame in memory; its size must be scan.json's, its bytes are not
// checked: a raw edited since renders as it is now)
// (through dust.js on the way when the frame has dust removal) through
// the engine (ftweb.js renderBegin/Rows/End: today's libft, the scan's
// recipe, the frame's noise reduction) into out/NN.jpg and
// out/thumbs/NN.jpg, both staged and
// put in place only once both are whole; then scan.json's frames[].out
// says the recipe they were made with. "Update look" is that Render on a
// frame made by an older libft. A scan of a newer schema is shown read
// only (nothing rendered or written); a broken one says why; files a
// scan does not name are listed, never used. A v1 or v2 scan.json is
// read as v4 (library.js scanFromV1 to scanFromV3: no dust removal
// anywhere). Edit (editor.js): a frame's recipe changed while its print
// is watched, then rendered. Renders go one
// at a time (vwRender): a click here, a frame's dust removal from the
// review. index.html loads this deferred, after library.js, review.js
// and dust.js.
"use strict";

// the raw's rows per band of a render
const VW_BAND_ROWS = 64;
// the raw's first bytes, its header (ftw_render_begin reads the layout
// there: under 256 KiB for every frame the scanner makes)
const VW_HEAD_BYTES = 262144;
// the viewer's state: busy, the frame being rendered ("<id>/<n>", "":
// none; one at a time); said, each frame's last word by "<id>/<n>"
// ([text, bad]); urls, the thumbs' object URLs on screen (the browser's
// short-lived links to a file, let go at each redraw); gen, the latest
// redraw (an older one stops); libft, today's libft version
const vw = { busy: "", said: new Map(), urls: [], gen: 0, libft: "" };
const VW_CSS = `#lib .vw-grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:14px;margin:12px 0}
#lib figure{margin:0;border:var(--b);background:var(--paper);display:flex;flex-direction:column;min-width:0}
#lib figure img,#lib .vw-none{display:block;width:100%;aspect-ratio:1;object-fit:contain;background:var(--bed)}
#lib .vw-none{display:grid;place-items:center;color:var(--paper);font-size:11px}
#lib figcaption{padding:6px;display:flex;flex-wrap:wrap;gap:6px;align-items:center}
#lib figcaption button{flex:1 1 100%}#lib .vw-st{font-weight:700;text-transform:uppercase;font-size:11px}
#lib .vw-say{flex:1 1 100%;font-size:11px;overflow-wrap:anywhere}#lib .vw-say.err{color:var(--red)}
#lib .vw-st[data-state="rendered"]{color:#1a7f3c}#lib .vw-st[data-state^="raw"]{color:var(--red)}`;

// the #lib screen (index.html's route): built once, then the library
// read again (review.js's viewer() is the take-over watcher's, another
// thing)
async function libView() {
  const m = $("lib");
  if (!$("vw-say")) {
    const s = document.createElement("style");
    s.textContent = VW_CSS;
    document.head.append(s);
    m.innerHTML =
      '<section><h2><em>L</em>Library</h2><div class="row"><span id="vw-say" class="note"></span>' +
      '<button id="vw-allow" hidden>Allow access</button>' +
      '<button id="vw-again">Read the folder again</button></div></section><div id="vw-scans"></div>';
    $("vw-allow").onclick = async () => {
      await libPermission(true);
      await vwShow();
    };
    $("vw-again").onclick = () => vwShow();
  }
  await vwShow();
}

// a file's handle by its path from dir ("raw/01.dng"); a part missing
// throws (NotFoundError)
async function vwHandle(dir, path) {
  const parts = path.split("/");
  for (const p of parts.slice(0, -1)) dir = await dir.getDirectoryHandle(p);
  return dir.getFileHandle(parts[parts.length - 1]);
}
// a scan's folder
async function vwScanDir(id) {
  return (await lib.dir.getDirectoryHandle("scans")).getDirectoryHandle(id);
}
// the library read and drawn again: its words (the engine's, as card
// C's: output.js outWords; null when its scans can be listed), then
// each scan
async function vwShow() {
  const g = ++vw.gen,
    say = $("vw-say"),
    host = $("vw-scans");
  await libBooted;
  // library.json and the permission as they are now (no prompt)
  if (lib.dir) await libRefresh();
  if (g !== vw.gen) return;
  const v = (await outWords()).viewer,
    words = v.words;
  if (g !== vw.gen) return;
  $("vw-allow").hidden = !v.allow;
  let r = null;
  if (!words)
    try {
      if (!vw.libft) vw.libft = await ft("version");
      r = await libScans();
    } catch (e) {
      r = null;
      say.textContent = "library: " + libErr(e);
      say.classList.add("err");
    }
  if (g !== vw.gen) return;
  for (const u of vw.urls) URL.revokeObjectURL(u);
  vw.urls = [];
  host.innerHTML = "";
  if (!r) {
    if (words) {
      say.textContent = words.text;
      say.classList.toggle("err", words.bad);
    }
    return;
  }
  const ro = lib.state === "newer";
  say.textContent = "library: " + lib.dir.name + " · " + r.scans.length + " scans" +
    (ro ? " · " + lib.why + ": read only, nothing is rendered or written" : "") +
    (r.unknown.length ? " · not scans (left as they are): " + r.unknown.join(", ") : "");
  say.classList.toggle("err", ro);
  for (const s of r.scans.slice().reverse()) {
    const sec = await vwScan(s, ro);
    if (g !== vw.gen) return;
    host.append(sec);
  }
}

// one scan's section: its words, its frames, the files it does not name
async function vwScan(s, ro) {
  const sec = document.createElement("section"),
    h = document.createElement("h2"),
    note = document.createElement("p");
  sec.className = "vw-scan";
  sec.dataset.id = s.id;
  sec.dataset.state = s.state;
  h.innerHTML = "<em>S</em>";
  h.append(s.id);
  note.className = "note";
  sec.append(h, note);
  // its words and tiles from the engine (qx_library_view.c): the line,
  // each frame's state and button (Render only into a writable library
  // with the strip's balance there)
  const v = await ft("libraryTiles", { look: s, read_only: ro, writable: libWritable(), libft: vw.libft });
  note.textContent = v.note;
  note.classList.toggle("err", v.bad);
  if (!v.tiles) return sec;
  const grid = document.createElement("div");
  grid.className = "vw-grid";
  const dir = await vwScanDir(s.id).catch(() => null);
  for (const t of v.tiles) grid.append(await vwFrame(s.id, t, dir));
  sec.append(grid);
  if (v.unknown) {
    const u = document.createElement("p");
    u.className = "note vw-unknown";
    u.textContent = v.unknown;
    sec.append(u);
  }
  return sec;
}

// one frame's tile (t: the engine's, vwScan): its thumb (when out/ holds
// it), number and name, its state, the button, its last word
async function vwFrame(id, t, dir) {
  const fig = document.createElement("figure"),
    cap = document.createElement("figcaption"),
    state = t.state,
    key = id + "/" + t.n,
    label = t.label;
  fig.dataset.n = t.n;
  fig.dataset.state = state;
  let pic = null;
  if (t.thumb && dir)
    try {
      const u = URL.createObjectURL(await (await vwHandle(dir, t.thumb)).getFile());
      vw.urls.push(u);
      pic = document.createElement("img");
      pic.src = u;
      pic.alt = "frame " + label;
    } catch (e) {
      // no thumbnail: the placeholder below
    }
  if (!pic) {
    pic = document.createElement("div");
    pic.className = "vw-none";
    pic.textContent = "no picture";
  }
  const b = document.createElement("b"),
    st_ = document.createElement("span"),
    said = document.createElement("span"),
    w = vw.said.get(key);
  b.textContent = label;
  st_.className = "vw-st";
  st_.dataset.state = state;
  st_.textContent = t.text;
  said.className = "vw-say";
  if (w) {
    said.textContent = w[0];
    said.classList.toggle("err", w[1]);
  }
  cap.append(b, st_);
  if (t.render) {
    const btn = document.createElement("button");
    btn.textContent = t.render;
    btn.dataset.act = "render";
    btn.disabled = !!vw.busy;
    btn.onclick = () => vwRender(id, t.n);
    cap.append(btn);
  }
  // its recipe changed while its print is watched (editor.js): a raw
  // there at its size, the strip's balance there
  if (t.edit) {
    const ed = document.createElement("button");
    ed.textContent = "Edit";
    ed.dataset.act = "edit";
    ed.onclick = () => edOpen(id, t.n);
    cap.append(ed);
  }
  cap.append(said);
  fig.append(pic, cap);
  return fig;
}

// a frame's last word, on its tile now and after redraws
function vwSay(key, text, bad) {
  vw.said.set(key, [text, !!bad]);
  const [id, n] = key.split("/"),
    sec = [...document.querySelectorAll("#lib .vw-scan")].find((x) => x.dataset.id === id),
    el = sec && sec.querySelector('figure[data-n="' + n + '"] .vw-say');
  if (!el) return;
  el.textContent = text;
  el.classList.toggle("err", !!bad);
}
function vwButtons() {
  for (const b of document.querySelectorAll('#lib [data-act="render"]')) b.disabled = !!vw.busy;
  if (typeof edButtons === "function") edButtons();
}

// frame n of scan id rendered again, after the renders asked before (a
// click here; the review's outRender, tell: its words there too) -> a
// promise, never rejected (each step says where it is)
let vwChain = Promise.resolve();
function vwRender(id, n, tell) {
  // the buttons held at once (one render at a time)
  if (!vw.busy) {
    vw.busy = id + "/" + n;
    vwButtons();
  }
  vwChain = vwChain.then(() => vwRenderNow(id, n, tell)).catch(() => {});
  return vwChain;
}
// frame n of scanRead's answer r checked before a render or an edit
// (the engine's checks, qx_library_view.c; size: the raw's in bytes,
// null: not read yet) -> a promise of {raw, bytes, proxy, jpg, thumb,
// jpg_name, thumb_name}: the raw and the render's files; a refusal
// rejects with why
async function vwCheck(r, n, size) {
  const v = await ft("libraryFrame", { read: r, n, size });
  if (v.why) throw new Error(v.why);
  return v;
}
// frame n of scan id rendered again with today's libft, its dust taken
// off on the way (dust.js) when the frame has dust removal. Each step
// says where it is; a refusal says why and leaves out/ and scan.json as
// they were
async function vwRenderNow(id, n, tell) {
  const key = id + "/" + n,
    say = (m, bad) => {
      vwSay(key, m, bad);
      if (tell) tell(m, bad);
    },
    open = [];
  let rendering = false,
    clean = null,
    written = "";
  vw.busy = key;
  vwButtons();
  try {
    if (!libWritable()) throw new Error("no library open for writing (card C)");
    // scan.json's checks (the engine's: qx_library_view.c), its raw's
    // size checked again once read; v: the raw and the render's files
    const r = await scanRead(id),
      v = await vwCheck(r, n, null),
      s = r.scan,
      f = s.frames.find((x) => x.n === n);
    const dir = await vwScanDir(id),
      file = async (path) => {
        try {
          return await (await vwHandle(dir, path)).getFile();
        } catch (e) {
          throw new Error(path + (e.name === "NotFoundError" ? " is not in the scan's folder" : ": " + libErr(e)), { cause: e });
        }
      },
      raw = await file(v.raw);
    await vwCheck(r, n, raw.size);
    const proxy = new Uint8Array(await (await file(v.proxy)).arrayBuffer()),
      head = new Uint8Array(await raw.slice(0, VW_HEAD_BYTES).arrayBuffer()),
      recipe = { frame: n, stock: s.stock, look: s.look, cmyd: f.cmyd.slice(), rotate: f.rotate,
                 detail: f.detail, job: s.job || s.detected, thumb: THUMB_EDGE };
    rendering = true;
    const b = await ft.t("renderBegin", [proxy.buffer, head.buffer], recipe, proxy, head, raw.size);
    // its files (vwCheck's): the names scan.json has, else the raw's
    // (raw/01_2.dng: out/01_2.jpg); out/ made again when deleted
    const jpgPath = v.jpg,
      thumbPath = v.thumb,
      outDir = await dir.getDirectoryHandle("out", { create: true }),
      jpg = await vwSink(outDir, v.jpg_name),
      thumbs = await outDir.getDirectoryHandle("thumbs", { create: true });
    open.push(jpg);
    // the frame's own balance first: every row as scanned, once (the
    // last band begins the JPEG)
    for (let row = 0; row < b.rows; row += VW_BAND_ROWS) {
      const at = b.data + row * b.rowBytes,
        want = Math.min(VW_BAND_ROWS, b.rows - row) * b.rowBytes,
        band = new Uint8Array(await raw.slice(at, at + want).arrayBuffer());
      if (band.length !== want) throw new Error(f.raw.file + " ended before its last row");
      const x = await ft.t("renderMeasure", [band.buffer], band);
      if (x.jpg.length) await jpg.put(x.jpg);
      say("measuring " + f.raw.file + " " + Math.floor((100 * (row + want / b.rowBytes)) / b.rows) + " %");
    }
    // with dust removal: the rows through dust.js (16-bit RGB, as stored),
    // its cleaned rows to the engine as they come
    if (f.dust) {
      if (b.rowBytes !== b.columns * 6)
        throw new Error(f.raw.file + ": rows of " + b.rowBytes + " bytes; dust removal reads 16-bit RGB");
      say("dust removal: starting the GPU");
      clean = await dustCleaner(b.columns, b.rows, f.ppi || s.ppi);
    }
    let left = b.rows;
    for (let row = 0; row < b.rows; row += VW_BAND_ROWS) {
      const at = b.data + row * b.rowBytes,
        want = Math.min(VW_BAND_ROWS, b.rows - row) * b.rowBytes,
        band = new Uint8Array(await raw.slice(at, at + want).arrayBuffer());
      if (band.length !== want) throw new Error(f.raw.file + " ended before its last row");
      const rows = clean ? await clean.push(band) : band;
      if (rows.length) {
        const x = await ft.t("renderRows", [rows.buffer], rows);
        if (x.jpg.length) await jpg.put(x.jpg);
        left = x.left;
      }
      say((clean ? "dust removal and rendering " : "rendering ") + jpgPath + " " +
          Math.floor((100 * (row + want / b.rowBytes)) / b.rows) + " %");
    }
    if (clean) clean.end();
    if (left) throw new Error("the engine still waits for " + left + " rows of " + f.raw.file);
    rendering = false;
    const e = await ft("renderEnd");
    if (!e.thumb) throw new Error("the engine made no thumb");
    await jpg.put(e.jpg);
    const thumb = await vwSink(thumbs, v.thumb_name);
    open.push(thumb);
    await thumb.put(e.thumb);
    // both whole: each put in place of the one before
    await jpg.close();
    await thumb.close();
    open.length = 0;
    written = jpgPath + " and its thumb written";
    await vwRecord(id, n, { file: jpgPath, thumb: thumbPath, libft: vw.libft || (await ft("version")),
                           stock: s.stock, look: s.look, cmyd: f.cmyd.slice(), rotate: f.rotate,
                           dust: f.dust, detail: Object.assign({}, f.detail) });
    say("rendered " + jpgPath + (f.dust ? " with dust removal" : "") +
        (f.detail.nr_sensor > 0 ? "" : " without noise reduction") + " with libft " + vw.libft);
  } catch (e) {
    if (rendering) await ft("renderAbort").catch(() => {});
    for (const x of open) await x.abort();
    const why = (e && e.message) || String(e);
    say(written ? written + ", scan.json not updated: " + why
                : "not rendered: " + why + "; out/ and scan.json left as they were", true);
  } finally {
    if (clean) clean.free();
    // the screen drawn again when it is built (the buttons held off),
    // then the next one
    if ($("vw-say")) await vwShow();
    vw.busy = "";
    vwButtons();
  }
}
// a file in dir written whole: its bytes staged (createWritable) and put
// in place of the old file at close; abort drops them (a file there
// before stays as it was; one made for this write goes again)
async function vwSink(dir, name) {
  let was = true;
  try {
    await dir.getFileHandle(name);
  } catch (e) {
    was = false;
  }
  const w = await (await dir.getFileHandle(name, { create: true })).createWritable();
  return {
    put: (b) => w.write(b),
    close: () => w.close(),
    async abort() {
      await w.abort().catch(() => {});
      if (!was) await dir.removeEntry(name).catch(() => {});
    },
  };
}
// frame n's out in scan id's scan.json (read again after the writes
// queued on it: one chain per scan, library.js); the review holding the
// scan open keeps it in its own copy too (its next save writes that)
async function vwRecord(id, n, out) {
  await (scanChains.get(id) || Promise.resolve()).catch(() => {});
  const now = await scanRead(id);
  if (now.state !== "ok") throw new Error("scan.json " + now.state + ": " + now.why + ": " + out.file + " not recorded");
  const e = now.scan.frames.find((x) => x.n === n);
  if (!e) throw new Error("frame " + n + " is no longer in scan.json: " + out.file + " not recorded");
  e.out = out;
  if (typeof scanAt === "string" && scanAt === id && scan) {
    const m = scan.frames.find((x) => x.n === n);
    if (m) m.out = Object.assign({}, out, { cmyd: out.cmyd.slice(), detail: Object.assign({}, out.detail) });
  }
  await scanWrite(id, now.scan);
}
