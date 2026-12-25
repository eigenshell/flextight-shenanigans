// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const vw = { renderingFrameKey: "", lastWordByFrameKey: new Map(), thumbObjectUrls: [], latestRedraw: 0, libftVersion: "", rawsOnlyThroughTheFileChooser: false, scanFolders: [] };
const VW_CSS = `#lib .vw-grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:14px;margin:12px 0}
#lib figure{margin:0;border:var(--b);background:var(--paper);display:flex;flex-direction:column;min-width:0}
#lib figure img,#lib .vw-none{display:block;width:100%;aspect-ratio:1;object-fit:contain;background:var(--bed)}
#lib .vw-none{display:grid;place-items:center;color:var(--paper);font-size:11px}
#lib figcaption{padding:6px;display:flex;flex-wrap:wrap;gap:6px;align-items:center}
#lib figcaption button{flex:1 1 100%}#lib .vw-st{font-weight:700;text-transform:uppercase;font-size:11px}
#lib .vw-size{flex:1 1 100%;font-size:11px}#lib .vw-say{flex:1 1 100%;font-size:11px;overflow-wrap:anywhere}#lib .vw-say.err{color:var(--red)}
#lib .vw-st[data-state="developed"]{color:#1a7f3c}#lib .vw-st[data-state^="raw"]{color:var(--red)}
#lib .vw-head{justify-content:space-between}#lib .vw-path{overflow-wrap:anywhere}#lib .vw-del{background:var(--red);color:#fff}
#lib dialog{background:var(--paper);color:var(--ink);border:var(--b);box-shadow:12px 12px 0 var(--ink);padding:18px;max-width:min(92vw,460px)}#lib dialog::backdrop{background:#0006}`;

async function libView() {
  const m = $("lib");
  if (!$("vw-say")) {
    const s = document.createElement("style");
    s.textContent = VW_CSS;
    document.head.append(s);
    m.innerHTML =
      '<section><h2>Library</h2><div class="row"><span id="vw-say" class="note"></span>' +
      '<button id="vw-allow" hidden>Allow access</button>' +
      '<input id="vw-raws-picker" type="file" webkitdirectory multiple hidden>' +
      '<button id="vw-again">Read the folder again</button></div></section><div id="vw-scans"></div>' +
      '<dialog id="vw-dlg"><p id="vw-dq"></p><div class="row"><button id="vw-dy" class="vw-del">Delete</button>' +
      '<button id="vw-dn">Keep</button></div></dialog>';
    $("vw-allow").onclick = async () => {
      await libPermission(true);
      await vwShow();
    };
    $("vw-again").onclick = () => (vw.rawsOnlyThroughTheFileChooser ? $("vw-raws-picker").click() : vwShow());
    $("vw-raws-picker").onchange = async () => {
      const picker = $("vw-raws-picker"),
        chosen = picker.files.length,
        kept = libKeepFilesPickedWithoutFolderAccess(picker.files, vw.scanFolders);
      picker.value = "";
      await vwShow();
      if (!kept) {
        $("vw-say").textContent = "nothing from this library in what was chosen (" + chosen + " files): choose the library folder itself";
        $("vw-say").classList.add("err");
      }
    };
  }
  await vwShow();
}

async function vwScanDir(id) {
  return libFolder((await libPlace(id)).folder);
}
async function vwShow() {
  const thisRedraw = ++vw.latestRedraw,
    say = $("vw-say"),
    host = $("vw-scans");
  await libBooted;
  if (lib.dir) await libRefresh();
  if (thisRedraw !== vw.latestRedraw) return;
  const v = (await outWords()).viewer,
    words = v.words;
  if (thisRedraw !== vw.latestRedraw) return;
  $("vw-allow").hidden = !v.allow;
  let listing = null;
  if (!words)
    try {
      listing = await libScans();
      listing.dngNamesRefused = await libFolderAccessRefusesDngNames(lib.dir);
    } catch (e) {
      listing = null;
      say.textContent = "library: " + libErr(e);
      say.classList.add("err");
    }
  if (thisRedraw !== vw.latestRedraw) return;
  for (const u of vw.thumbObjectUrls) URL.revokeObjectURL(u);
  vw.thumbObjectUrls = [];
  host.innerHTML = "";
  if (!listing) {
    if (words) {
      say.textContent = words.text;
      say.classList.toggle("err", words.bad);
    }
    return;
  }
  const readOnly = lib.state === "newer",
    someNamedFilesHidden = !libFilesPickedWithoutFolderAccess.size && listing.dngNamesRefused &&
      listing.scans.some((s) => s.namedFilesNotListed);
  vw.rawsOnlyThroughTheFileChooser = listing.dngNamesRefused;
  vw.scanFolders = listing.scans.map((s) => s.id);
  $("vw-again").textContent = someNamedFilesHidden ? "Read the folder" : "Read the folder again";
  say.textContent = "library: " + lib.dir.name + " · " + listing.scans.length + " scans" +
    (someNamedFilesHidden
      ? " · Read the folder and choose this library folder to see the raws"
      : "") +
    (readOnly ? " · " + lib.why + ": read only, nothing is developed or written" : "") +
    (listing.unknown.length ? " · not scans (left as they are): " + listing.unknown.join(", ") : "");
  say.classList.toggle("err", readOnly);
  for (const s of listing.scans.slice().reverse()) {
    const sec = await vwScan(s, readOnly);
    if (thisRedraw !== vw.latestRedraw) return;
    host.append(sec);
  }
}

async function vwScan(s, readOnly) {
  const sec = document.createElement("section"),
    h = document.createElement("h2");
  sec.className = "vw-scan";
  sec.dataset.id = s.id;
  sec.dataset.state = (s.previews.find((p) => p.scan) || s.previews[0]).state;
  h.textContent = s.id;
  const head = document.createElement("div"),
    path = document.createElement("span"),
    del = document.createElement("button");
  head.className = "row vw-head";
  path.className = "note vw-path";
  path.textContent = lib.dir.name + "/scans/" + s.id;
  del.className = "vw-del";
  del.textContent = "Delete scan";
  del.disabled = readOnly || !libWritable();
  del.onclick = () => vwDelete(s);
  head.append(path, del);
  sec.append(h, head);
  const grid = document.createElement("div"),
    dir = await libFolder(s.id).catch(() => null),
    paragraph = (className, text) => {
      const p = document.createElement("p");
      p.className = className;
      p.textContent = text;
      sec.append(p);
    };
  grid.className = "vw-grid";
  let unknown = "";
  for (const look of s.previews) {
    const v = await ft("libraryTiles", { look, read_only: readOnly, writable: libWritable() });
    paragraph(v.bad ? "note err" : "note", v.note);
    for (const t of v.tiles || []) grid.append(await vwFrame(look.id, t, dir));
    unknown = unknown || v.unknown;
  }
  if (s.previews.some((p) => p.scan)) sec.append(grid);
  if (unknown) paragraph("note vw-unknown", unknown);
  return sec;
}

function vwAsk(question) {
  const d = $("vw-dlg");
  $("vw-dq").textContent = question;
  return new Promise((answer) => {
    $("vw-dy").onclick = () => {
      d.close();
      answer(true);
    };
    $("vw-dn").onclick = () => {
      d.close();
      answer(false);
    };
    d.oncancel = () => answer(false);
    d.showModal();
  });
}
async function vwDelete(drawn) {
  const say = $("vw-say");
  try {
    const s = await folderLook(drawn.id, await libFolder(drawn.id)),
      { tasks } = await api("/api/tasks");
    for (const task of tasks) task.strip = (await libPlace(task.strip)).folder;
    const refusal = (await ft("queue", "deleteRefusal", JSON.stringify({ strips: [s.id], tasks }))).why;
    if (refusal) throw new Error(refusal);
    const files = s.frameFilesOnDisk;
    const mayHoldMore = s.previews.some((p) => !p.scan),
      what = files
        ? s.id + " and its " + files + (files === 1 ? " file" : " files") + " from the disk?"
        : s.id + " from the disk? A record in it cannot be read: it may hold scans this browser does not show.";
    if ((files || mayHoldMore) && !(await vwAsk("Delete " + what + " This cannot be undone."))) return;
    await libRemoveFolder(await lib.dir.getDirectoryHandle("scans"), s.id, s.namedFiles);
    if (ls("last") === s.id) ls("last", "");
    await vwShow();
    say.textContent += " · deleted " + s.id;
  } catch (e) {
    say.textContent = "delete " + drawn.id + ": " + libErr(e);
    say.classList.add("err");
  }
}
async function vwFrame(id, tile, dir) {
  const fig = document.createElement("figure"),
    cap = document.createElement("figcaption"),
    state = tile.state,
    key = id + "/" + tile.n,
    label = tile.label;
  fig.dataset.scan = id;
  fig.dataset.n = tile.n;
  fig.dataset.state = state;
  let pic = null;
  if (tile.thumb && dir)
    try {
      const u = URL.createObjectURL(await (await libFileAt(dir, tile.thumb)).getFile());
      vw.thumbObjectUrls.push(u);
      pic = document.createElement("img");
      pic.src = u;
      pic.alt = "frame " + label;
    } catch (noThumbnail) {
      pic = null;
    }
  if (!pic) {
    pic = document.createElement("div");
    pic.className = "vw-none";
    pic.textContent = "no picture";
  }
  const b = document.createElement("b"),
    stateSpan = document.createElement("span"),
    said = document.createElement("span"),
    lastWord = vw.lastWordByFrameKey.get(key);
  b.textContent = label;
  stateSpan.className = "vw-st";
  stateSpan.dataset.state = state;
  stateSpan.textContent = tile.state;
  said.className = "vw-say";
  if (lastWord) {
    said.textContent = lastWord[0];
    said.classList.toggle("err", lastWord[1]);
  }
  cap.append(b, stateSpan);
  if (tile.size) {
    const sizeSpan = document.createElement("span");
    sizeSpan.className = "vw-size";
    sizeSpan.textContent = tile.size;
    cap.append(sizeSpan);
  }
  if (tile.edit) {
    const editButton = document.createElement("button");
    editButton.textContent = "Edit";
    editButton.onclick = () => edOpen(id, tile.n);
    cap.append(editButton);
  }
  cap.append(said);
  fig.append(pic, cap);
  return fig;
}

function vwSay(key, text, bad) {
  vw.lastWordByFrameKey.set(key, [text, !!bad]);
  const [id, n] = key.split("/"),
    figure = [...document.querySelectorAll("#lib figure")].find((x) => x.dataset.scan === id && x.dataset.n === n),
    wordElement = figure && figure.querySelector(".vw-say");
  if (!wordElement) return;
  wordElement.textContent = text;
  wordElement.classList.toggle("err", !!bad);
}
function vwButtons() {
  if (typeof edButtons === "function") edButtons();
}

let vwRenderQueue = Promise.resolve();
function vwRender(id, n, tell, stillWantedOrNull) {
  if (!vw.renderingFrameKey) {
    vw.renderingFrameKey = id + "/" + n;
    vwButtons();
  }
  const { dir } = lib;
  const renderUnlessMadeMeanwhile = () => {
    if (!stillWantedOrNull || stillWantedOrNull()) return vwRenderNow(id, n, tell, dir);
    if (tell) tell("its JPEG is already made this way: not developed again");
    return vwRedrawThenEndTheRender();
  };
  vwRenderQueue = vwRenderQueue.then(renderUnlessMadeMeanwhile).catch(() => {});
  return untilDone(vwRenderQueue, DEVELOPING);
}
async function vwCheck(scanReadAnswer, n, rawSizeBytesOrNull, outFolderNames) {
  const v = await ft("libraryFrame", { read: scanReadAnswer, n, size: rawSizeBytesOrNull, names: outFolderNames || [] });
  if (v.why) throw new Error(v.why);
  return v;
}
async function vwRenderNow(id, n, tell, library) {
  const key = id + "/" + n,
    say = (m, bad) => {
      vwSay(key, m, bad);
      if (tell) tell(m, bad);
    },
    open = [];
  let rendering = false,
    cleaner = null,
    written = "";
  vw.renderingFrameKey = key;
  vwButtons();
  try {
    if (!libWritable()) throw new Error("no library open for writing (the Library card)");
    if (!(await isSameLibrary(library, lib.dir))) throw new Error("another library was opened");
    const r = await scanRead(id, library),
      dir = await vwScanDir(id),
      outDir = await dir.getDirectoryHandle("out", { create: true }),
      v = await vwCheck(r, n, null, [...(await libList(outDir)).keys()]),
      s = r.scan,
      f = s.frames.find((answer) => answer.n === n),
      rowsPerBand = (await libSizes()).render_band_rows;
    const file = async (path) => {
        try {
          return await libScanFile(id, dir, path);
        } catch (e) {
          throw new Error(path + (e.name === "NotFoundError" ? " is not in the scan's folder" : ": " + libErr(e)), { cause: e });
        }
      },
      raw = await file(v.raw);
    await vwCheck(r, n, raw.size);
    const head = new Uint8Array(await raw.slice(0, await ft("dngHeadBytes")).arrayBuffer()),
      recipe = { frame: n, emulsion: s.emulsion, paper: s.paper, cmyd: f.cmyd.slice(), tone: f.tone.slice(), rotate: f.rotate,
                 detail: f.detail, job: s.job || s.detected, thumb: await thumbLongSidePx() };
    rendering = true;
    const layout = await ft.t("renderBegin", [head.buffer], recipe, head, raw.size);
    const jpgPath = v.jpg_path,
      thumbPath = v.thumb_path,
      jpg = await vwStagedFile(outDir, v.jpg_name),
      thumbs = await outDir.getDirectoryHandle("thumbs", { create: true });
    open.push(jpg);
    const renderStartedAt = performance.now(),
      shortRead = (row, got, want) => {
        logSay("render", f.raw.file + ": short read at row " + row + ": " + got + " of " + want + " bytes");
        return new Error("this frame's raw file is incomplete");
      };
    logSay("render", "frame " + n + ": begin " + f.raw.file + " -> " + jpgPath + " " + layout.columns + "x" +
      layout.rows + " row " + layout.rowBytes + " bytes, dust " + (f.dust ? "on" : "off") +
      ", nr " + (f.detail.nr_sensor > 0 ? "on" : "off"));
    for (let row = 0; row < layout.rows; row += rowsPerBand) {
      const at = layout.data + row * layout.rowBytes,
        want = Math.min(rowsPerBand, layout.rows - row) * layout.rowBytes,
        band = new Uint8Array(await raw.slice(at, at + want).arrayBuffer());
      if (band.length !== want) throw shortRead(row, band.length, want);
      const answer = await ft.t("renderMeasure", [band.buffer], band);
      if (answer.jpg.length) await jpg.put(answer.jpg);
      say("developing " + Math.floor((50 * (row + want / layout.rowBytes)) / layout.rows) + " %");
    }
    logSay("render", "frame " + n + ": measure pass done in " + Math.round(performance.now() - renderStartedAt) + " ms");
    if (f.dust) {
      if (layout.rowBytes !== layout.columns * 6) {
        logSay("render", f.raw.file + ": rows of " + layout.rowBytes + " bytes, dust needs " + layout.columns * 6 + " (16-bit RGB)");
        throw new Error("dust removal cannot read this frame's raw file");
      }
      cleaner = await dustCleaner(layout.columns, layout.rows, f.ppi || s.ppi);
    }
    let left = layout.rows;
    for (let row = 0; row < layout.rows; row += rowsPerBand) {
      const at = layout.data + row * layout.rowBytes,
        want = Math.min(rowsPerBand, layout.rows - row) * layout.rowBytes,
        band = new Uint8Array(await raw.slice(at, at + want).arrayBuffer());
      if (band.length !== want) throw shortRead(row, band.length, want);
      const rows = cleaner ? await cleaner.pushCopyOf(band) : band;
      if (rows.length) {
        const answer = await ft.t("renderRows", [rows.buffer], rows);
        if (answer.jpg.length) await jpg.put(answer.jpg);
        left = answer.left;
      }
      say("developing " + (50 + Math.floor((50 * (row + want / layout.rowBytes)) / layout.rows)) + " %");
    }
    if (cleaner) await cleaner.end();
    if (left) {
      logSay("render", "engine still waits for " + left + " rows of " + f.raw.file);
      throw new Error("this frame's raw file is incomplete");
    }
    rendering = false;
    const e = await ft("renderEnd");
    if (!e.thumb) {
      logSay("render", "renderEnd returned no thumb");
      throw new Error("its thumbnail could not be made");
    }
    await jpg.put(e.jpg);
    const thumb = await vwStagedFile(thumbs, v.thumb_name);
    open.push(thumb);
    await thumb.put(e.thumb);
    await jpg.close();
    await thumb.close();
    open.length = 0;
    written = jpgPath + " and its thumb written";
    if (!vw.libftVersion) vw.libftVersion = await ft("version");
    await vwRecord(id, n, await libRule("out", { scan: s, n, file: jpgPath, thumb: thumbPath, libft: vw.libftVersion }),
                   { columns: layout.columns, rows: layout.rows }, library);
    logSay("render", "frame " + n + ": wrote " + jpgPath + " + " + thumbPath + " with libft " + vw.libftVersion +
      " in " + Math.round(performance.now() - renderStartedAt) + " ms");
    say("developed");
  } catch (e) {
    if (rendering) await ft("renderAbort").catch(() => {});
    for (const stagedFile of open) await stagedFile.abort();
    const why = (e && e.message) || String(e);
    logSay("render", "frame " + n + ": failed: " + why + (written ? " (" + written + ", scan.json not updated)" : ""));
    say((written ? "developed, but not recorded in the library: " : "not developed: ") +
      textForUser(e, "open the frame in the Library and press Develop"), true);
  } finally {
    if (cleaner) cleaner.free();
    await vwRedrawThenEndTheRender();
  }
}
async function vwRedrawThenEndTheRender() {
  if ($("vw-say")) await vwShow();
  vw.renderingFrameKey = "";
  vwButtons();
}
async function vwStagedFile(dir, name) {
  let existedBefore = true;
  try {
    await dir.getFileHandle(name);
  } catch (e) {
    existedBefore = false;
  }
  const writable = await (await dir.getFileHandle(name, { create: true })).createWritable();
  return {
    put: (bytes) => writable.write(bytes),
    close: () => writable.close(),
    async abort() {
      await writable.abort().catch(() => {});
      if (!existedBefore) await dir.removeEntry(name).catch(() => {});
    },
  };
}
async function vwRecord(id, n, out, rawColumnsAndRows, library) {
  await (scanWriteQueues.get(id) || Promise.resolve()).catch(() => {});
  const now = await scanRead(id, library),
    reviewHoldsThisScan = await isOpenFromThisLibrary(id),
    recorded = await libRule("record", { read: now, n, out, raw: rawColumnsAndRows, review_holds: reviewHoldsThisScan });
  if (recorded.why) throw new Error(recorded.why);
  const changed = recorded.change ? scanChange(recorded.change) : null;
  await scanWrite(id, recorded.scan, false, library);
  const r = await changed;
  if (r && r.gone.length) {
    const dir = await vwScanDir(id),
      sub = (parent, name) => (parent ? parent.getDirectoryHandle(name).catch(() => null) : null),
      out = await sub(dir, "out"),
      folders = { raw: await sub(dir, "raw"), out, thumbs: await sub(out, "thumbs") };
    await Promise.all(r.gone.map((path) => scanGone(folders, path)));
  }
}
