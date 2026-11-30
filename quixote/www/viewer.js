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

// the library's words on top: [text, bad]; null when its scans can be
// listed
function vwLibWords() {
  if (typeof showDirectoryPicker !== "function") return [LIB_NO_API, true];
  if (!lib.dir) return [lib.why || "no library chosen: choose its folder on the scan screen (card C)", !!lib.why];
  const n = lib.dir.name;
  if (lib.perm === "prompt") return [n + ": " + OUT_ASK, false];
  if (lib.perm === "denied") return [n + ": the browser refused access: Allow access", true];
  if (lib.state === "not-a-library") return [n + " is not a library (" + lib.why + "): card C makes one", true];
  if (lib.state === "broken") return [n + ": " + lib.why + ": nothing is read or written", true];
  if (lib.state !== "library" && lib.state !== "newer") return [n + ": " + (lib.why || "not opened"), true];
  return null;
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
const vwSame = (a, b) => a.length === b.length && a.every((x, i) => x === b[i]);
// frame f of scan s as libScans found it (look: {raw, out}) -> [its
// state, the button's words ("": none)]
function vwState(s, f, look) {
  if (!f.raw) return ["not scanned", ""];
  if (look.raw === "missing") return ["raw missing", ""];
  if (look.raw === "size changed") return ["raw changed", ""];
  if (look.out !== "rendered") return ["not rendered", "Render"];
  const o = f.out;
  if (o.stock !== s.stock || o.look !== s.look || !vwSame(o.cmyd, f.cmyd) || o.rotate !== f.rotate ||
      o.dust !== f.dust || o.detail.nr_sensor !== f.detail.nr_sensor ||
      o.detail.nr_chroma !== f.detail.nr_chroma)
    return ["out of date", "Render"];
  return ["rendered", o.libft === vw.libft ? "Render again" : "Update look"];
}
// the name a person reads for a stock (the engine's list, else its id)
function vwStockName(id) {
  const e = (typeof ems === "object" ? ems : []).find((x) => x.id === id);
  return e ? e.name : id;
}

// the library read and drawn again: its words, then each scan
async function vwShow() {
  const g = ++vw.gen,
    say = $("vw-say"),
    host = $("vw-scans");
  await libBooted;
  // library.json and the permission as they are now (no prompt)
  if (lib.dir) await libRefresh();
  if (g !== vw.gen) return;
  const words = vwLibWords();
  $("vw-allow").hidden = !(lib.dir && (lib.perm === "prompt" || lib.perm === "denied"));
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
      say.textContent = words[0];
      say.classList.toggle("err", words[1]);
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
  if (s.state !== "ok") {
    note.textContent = s.state === "read-only"
      ? "read only: " + s.why + ": nothing is rendered or written here"
      : "broken: " + s.why + ": shown as it is, never written over";
    note.classList.toggle("err", s.state === "broken");
    return sec;
  }
  const o = s.scan,
    canRender = !ro && libWritable() && s.proxy === "ok";
  note.textContent = o.created.replace("T", " ") + " · " + vwStockName(o.stock) + " · " +
    (o.look ? "on " + o.look : "the stock's own print") + " · " + o.ppi + " ppi" +
    (s.proxy === "missing" ? " · " + o.proxy + " (the strip's balance) is missing: no frame can be rendered" : "");
  const grid = document.createElement("div");
  grid.className = "vw-grid";
  const dir = await vwScanDir(s.id).catch(() => null);
  for (const look of s.frames) {
    const f = o.frames.find((x) => x.n === look.n);
    grid.append(await vwFrame(s.id, o, f, look, dir, canRender));
  }
  sec.append(grid);
  if (s.unknown.length) {
    const u = document.createElement("p");
    u.className = "note vw-unknown";
    u.textContent = "files this scan does not name (left as they are, never used): " + s.unknown.join(", ");
    sec.append(u);
  }
  return sec;
}

// one frame's tile: its thumb (when out/ holds it), number and name, its
// state, the button, its last word
async function vwFrame(id, s, f, look, dir, canRender) {
  const fig = document.createElement("figure"),
    cap = document.createElement("figcaption"),
    [state, act] = vwState(s, f, look),
    key = id + "/" + f.n,
    label = String(f.n).padStart(2, "0") + (f.name ? " " + f.name : "");
  fig.dataset.n = f.n;
  fig.dataset.state = state;
  let pic = null;
  if (look.out === "rendered" && dir)
    try {
      const u = URL.createObjectURL(await (await vwHandle(dir, f.out.thumb)).getFile());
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
  st_.textContent = state +
    (state === "rendered" && f.out.libft !== vw.libft ? " with libft " + f.out.libft + " (today " + vw.libft + ")" : "");
  said.className = "vw-say";
  if (w) {
    said.textContent = w[0];
    said.classList.toggle("err", w[1]);
  }
  cap.append(b, st_);
  if (act && canRender) {
    const btn = document.createElement("button");
    btn.textContent = act;
    btn.dataset.act = "render";
    btn.disabled = !!vw.busy;
    btn.onclick = () => vwRender(id, f.n);
    cap.append(btn);
  }
  // its recipe changed while its print is watched (editor.js): a raw
  // there at its size, the strip's balance there
  if (canRender && look.raw === "ok") {
    const ed = document.createElement("button");
    ed.textContent = "Edit";
    ed.dataset.act = "edit";
    ed.onclick = () => edOpen(id, f.n);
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
    const r = await scanRead(id);
    if (r.state !== "ok") throw new Error("scan.json " + r.state + ": " + r.why);
    const s = r.scan,
      f = s.frames.find((x) => x.n === n);
    if (!f || !f.raw) throw new Error("frame " + n + " has no raw in scan.json");
    if (!s.proxy) throw new Error("scan.json names no strip proxy (the strip's balance)");
    const dir = await vwScanDir(id),
      file = async (path) => {
        try {
          return await (await vwHandle(dir, path)).getFile();
        } catch (e) {
          throw new Error(path + (e.name === "NotFoundError" ? " is not in the scan's folder" : ": " + libErr(e)), { cause: e });
        }
      },
      raw = await file(f.raw.file);
    if (raw.size !== f.raw.bytes)
      throw new Error(f.raw.file + " is " + raw.size + " bytes, scan.json recorded " + f.raw.bytes +
                      ": it changed since the scan");
    const proxy = new Uint8Array(await (await file(s.proxy)).arrayBuffer()),
      head = new Uint8Array(await raw.slice(0, VW_HEAD_BYTES).arrayBuffer()),
      recipe = { frame: n, stock: s.stock, look: s.look, cmyd: f.cmyd.slice(), rotate: f.rotate,
                 detail: f.detail, job: s.job || s.detected, thumb: THUMB_EDGE };
    rendering = true;
    const b = await ft.t("renderBegin", [proxy.buffer, head.buffer], recipe, proxy, head, raw.size);
    // its files: the names scan.json has, else the raw's (raw/01_2.dng:
    // out/01_2.jpg); out/ made again when deleted
    const base = f.raw.file.slice(4).replace(/\.dng$/, ""),
      jpgPath = f.out ? f.out.file : "out/" + base + ".jpg",
      thumbPath = f.out ? f.out.thumb : "out/thumbs/" + base + ".jpg",
      outDir = await dir.getDirectoryHandle("out", { create: true }),
      jpg = await vwSink(outDir, jpgPath.slice(4)),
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
    const thumb = await vwSink(thumbs, thumbPath.slice(11));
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
