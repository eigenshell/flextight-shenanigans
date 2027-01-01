// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const vw = { renderingFrameKey: "", lastWordByFrameKey: new Map(), latestRedraw: 0, libftVersion: "", rawsOnlyThroughTheFileChooser: false, scanFolders: [], folderShown: "", gridScrollY: 0, isGridScrollWanted: false, thumbsNearTheScreen: null };
const VW_CSS = `#lib .vw-grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:14px;margin:12px 0 0}
#lib figure{margin:0;border:var(--b);background:var(--paper);display:flex;flex-direction:column;min-width:0}
#lib figure img,#lib .vw-none{display:block;width:100%;aspect-ratio:1;object-fit:contain;background:var(--bed)}
#lib .vw-none{display:grid;place-items:center;color:var(--paper);font-size:11px}
#lib figcaption{padding:6px;display:flex;flex-wrap:wrap;gap:6px;align-items:center}
#lib figcaption button{flex:1 1 100%}#lib .vw-st{font-weight:700;text-transform:uppercase;font-size:11px;color:var(--red)}
#lib .vw-say{flex:1 1 100%;font-size:11px;overflow-wrap:anywhere}#lib .vw-say:empty{display:none}#lib .vw-say.err{color:var(--red)}
#lib .vw-head{justify-content:flex-end}#lib h2{max-width:100%;overflow-wrap:anywhere}#lib .vw-del{background:var(--red);color:#fff}
#lib.vw-in-folder #vw-top:not(:has(#vw-say:not(:empty),button:not([hidden]))){display:none}
#lib .vw-covers{display:grid;grid-template-columns:repeat(auto-fill,minmax(min(100%,440px),1fr));gap:30px 26px;align-items:start;margin-bottom:26px}
#lib .vw-cover{display:block;min-width:0;border:var(--b);box-shadow:var(--s);background:var(--plate);text-decoration:none}
#lib .vw-cover h3{margin:0;padding:8px 12px;border-top:var(--b);font:900 20px var(--d);letter-spacing:.03em;overflow-wrap:anywhere}
#lib .vw-sheet{padding:10px;background:var(--bed);color:var(--paper)}#lib .vw-sheet:not(:has(.vw-strip)){min-height:120px}#lib .vw-sheet p{margin:0;padding:38px 0;text-align:center}
#lib .vw-strip{position:relative;background:var(--bed2)}#lib .vw-strip+.vw-strip{margin-top:8px}
#lib .vw-strip>i{position:absolute}#lib .vw-strip>i:not(:has(img)){background:var(--bed);box-shadow:inset 0 0 0 1px #6b6b6b}
#lib .vw-strip img{display:block;width:100%;height:100%;object-fit:contain}
#lib dialog{background:var(--paper);color:var(--ink);border:var(--b);box-shadow:12px 12px 0 var(--ink);padding:18px;max-width:min(92vw,460px)}#lib dialog::backdrop{background:#0006}`;
const vwIsOnScreen = () => isLibraryAddress(location.hash.slice(1));
const vwAddressOf = (folder) => "#lib=" + encodeURIComponent(folder);
function vwFolderInTheAddress() {
  const [, folder] = /^#lib=(.*)$/.exec(location.hash) || ["", ""];
  try {
    return decodeURIComponent(folder);
  } catch (notEncoded) {
    return folder;
  }
}
function vwFreeThumbs(host) {
  for (const image of host.querySelectorAll("img")) URL.revokeObjectURL(image.src);
}
function vwReplaceDrawing(...children) {
  if (vw.thumbsNearTheScreen) vw.thumbsNearTheScreen.disconnect();
  vwFreeThumbs($("vw-scans"));
  $("vw-scans").replaceChildren(...children);
}
addEventListener("hashchange", () => {
  if (vwIsOnScreen() || !$("vw-scans")) return;
  vw.latestRedraw++;
  vwReplaceDrawing();
});

async function libView() {
  const m = $("lib");
  if (!$("vw-say")) {
    const s = document.createElement("style");
    s.textContent = VW_CSS;
    document.head.append(s);
    m.innerHTML =
      '<section id="vw-top"><h2>Library</h2><div class="row"><span id="vw-say" class="note"></span>' +
      '<button id="vw-allow" hidden>Allow access</button>' +
      '<input id="vw-raws-picker" type="file" webkitdirectory multiple hidden>' +
      '<input id="vw-log-input" type="file" hidden><button id="vw-log-file">Open a log file</button>' +
      '<button id="vw-again">Read the folder again</button></div></section><div id="vw-scans"></div>' +
      '<dialog id="vw-dlg"><p id="vw-dq"></p><div class="row"><button id="vw-dy" class="vw-del">Delete</button>' +
      '<button id="vw-dn">Keep</button></div></dialog>';
    $("vw-log-file").onclick = () => $("vw-log-input").click();
    $("vw-log-input").onchange = logViewFileChosen;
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
  const folder = vwFolderInTheAddress();
  if (folder !== vw.folderShown) {
    lgView.request++;
    vw.isGridScrollWanted = !folder;
    if (folder) scrollTo(0, 0);
  }
  vw.folderShown = folder;
  await vwShow();
}

async function vwScanDir(id) {
  return libFolder((await libPlace(id)).folder);
}
async function vwShow() {
  const thisRedraw = ++vw.latestRedraw,
    isOvertaken = () => thisRedraw !== vw.latestRedraw,
    logErrorBefore = lgView.error,
    folder = vwFolderInTheAddress(),
    say = $("vw-say");
  await libBooted;
  if (lib.dir) await libRefresh();
  if (isOvertaken()) return;
  const v = (await outWords()).viewer;
  let drawing = null,
    said = v.words;
  if (!said)
    try {
      drawing = await (folder ? vwFolderDrawing(folder) : vwGridDrawing(isOvertaken));
      said = drawing.said;
    } catch (e) {
      said = { text: "library: " + libErr(e), bad: true };
    }
  if (isOvertaken()) {
    if (drawing) drawing.children.forEach(vwFreeThumbs);
    return;
  }
  $("lib").classList.toggle("vw-in-folder", !!folder);
  $("vw-allow").hidden = !v.allow;
  $("vw-log-file").hidden = !!folder;
  vw.rawsOnlyThroughTheFileChooser = !!drawing && !!drawing.areRawsHidden;
  $("vw-again").hidden = !!folder && !vw.rawsOnlyThroughTheFileChooser;
  $("vw-again").textContent = drawing && drawing.areSomeRawsNotPicked ? "Read the folder" : "Read the folder again";
  say.textContent = said.text;
  say.classList.toggle("err", said.bad);
  vwReplaceDrawing(...(drawing ? drawing.children : []));
  if (!drawing) return;
  if (lgView.error && lgView.error !== logErrorBefore) logViewSay(lgView.error.text);
  if (drawing.fill) await drawing.fill();
}
const vwReadOnlySaid = () => lib.why + ": read only, nothing is developed or written";

async function vwGridDrawing(isOvertaken) {
  const { folders, unknown } = await libFoldersLastNameFirst(),
    isReadOnly = lib.state === "newer",
    covers = document.createElement("div");
  covers.className = "vw-covers";
  for (const folder of folders) covers.append((folder.cover = vwCover(folder.name)));
  return {
    said: {
      text: "library: " + lib.dir.name + " · " + folders.length + " scans" + (isReadOnly ? " · " + vwReadOnlySaid() : "") +
        (unknown.length ? " · not scans (left as they are): " + unknown.join(", ") : ""),
      bad: isReadOnly,
    },
    children: [covers],
    async fill() {
      const scrollYBefore = scrollY;
      vw.thumbsNearTheScreen = new IntersectionObserver(vwLoadThumbsOfCoversNearTheScreen, { rootMargin: "600px" });
      await libEachFewAtATime(folders, async ({ handle, cover }) => {
        if (!isOvertaken()) await vwCoverFill(cover, handle, isOvertaken);
      });
      if (isOvertaken() || !vw.isGridScrollWanted) return;
      vw.isGridScrollWanted = false;
      const hasTheUserScrolled = scrollY !== scrollYBefore;
      if (!hasTheUserScrolled) scrollTo(0, vw.gridScrollY);
    },
  };
}
function vwCover(folder) {
  const cover = document.createElement("a"),
    sheet = document.createElement("div"),
    name = document.createElement("h3");
  cover.className = "vw-cover";
  cover.dataset.id = folder;
  cover.href = vwAddressOf(folder);
  cover.onclick = () => (vw.gridScrollY = scrollY);
  sheet.className = "vw-sheet";
  name.textContent = folder;
  cover.append(sheet, name);
  return cover;
}
async function vwCoverFill(cover, dir, isOvertaken) {
  const names = [...(await libList(dir).catch(() => new Map())).keys()],
    previews = await libPreviewsIn(cover.dataset.id, dir, names).then((read) => read.previews, () => []),
    { words, strips } = await ft("libraryCover", { previews });
  if (isOvertaken()) return;
  const sheet = cover.querySelector(".vw-sheet");
  vwFreeThumbs(sheet);
  sheet.replaceChildren(...strips.map(({ width, width_per_height: widthPerHeight, frames }) => {
    const strip = document.createElement("div");
    strip.className = "vw-strip";
    Object.assign(strip.style, { width: width + "%", aspectRatio: widthPerHeight });
    for (const { thumb, turn_back: turnBack, left, top, width, height } of frames) {
      const place = document.createElement("i");
      Object.assign(place.style, { left: left + "%", top: top + "%", width: width + "%", height: height + "%", rotate: turnBack + "deg" });
      if (thumb) place.dataset.thumb = thumb;
      strip.append(place);
    }
    return strip;
  }));
  if (words) sheet.append(Object.assign(document.createElement("p"), { textContent: words }));
  vw.thumbsNearTheScreen.unobserve(cover);
  vw.thumbsNearTheScreen.observe(cover);
}
function vwLoadThumbsOfCoversNearTheScreen(changes, observer) {
  for (const { isIntersecting, target: cover } of changes) {
    if (!isIntersecting) continue;
    observer.unobserve(cover);
    for (const place of cover.querySelectorAll("i[data-thumb]")) vwThumbInto(place, cover.dataset.id);
  }
}
async function vwThumbInto(place, folder) {
  const file = await libFolder(folder).then((dir) => libFileAt(dir, place.dataset.thumb)).then((f) => f.getFile()).catch(() => null);
  if (!file || !place.isConnected) return;
  const image = document.createElement("img");
  image.alt = "";
  image.src = URL.createObjectURL(file);
  place.replaceChildren(image);
}

async function vwFolderDrawing(folder) {
  const dir = await libFolder(folder).catch((e) => {
    if (/^(NotFound|TypeMismatch|Type)Error$/.test(e.name)) return null;
    throw e;
  });
  if (!dir) return { said: { text: "", bad: false }, children: [vwNotInThisLibrary(folder)] };
  const look = await folderLook(folder, dir),
    areRawsHidden = await libFolderAccessRefusesDngNames(lib.dir),
    areSomeRawsNotPicked = !libFilesPickedWithoutFolderAccess.size && areRawsHidden && look.namedFilesNotListed,
    isReadOnly = lib.state === "newer",
    said = [isReadOnly && vwReadOnlySaid(),
            areSomeRawsNotPicked && "Read the folder and choose this library folder to see the raws"].filter(Boolean);
  vw.scanFolders = [folder];
  return { said: { text: said.join(" · "), bad: isReadOnly }, areRawsHidden, areSomeRawsNotPicked,
           children: [await vwScan(look, dir, isReadOnly)] };
}
function vwNotInThisLibrary(folder) {
  const section = document.createElement("section"),
    back = document.createElement("a"),
    said = document.createElement("p");
  said.className = "vw-not-here";
  said.textContent = folder + " is not in this library. ";
  back.href = "#lib";
  back.textContent = "Every scan in the library";
  said.append(back);
  section.append(said);
  return section;
}

async function vwScan(s, dir, readOnly) {
  const sec = document.createElement("section"),
    h = document.createElement("h2"),
    head = document.createElement("div"),
    del = document.createElement("button"),
    grid = document.createElement("div");
  sec.className = "vw-scan";
  sec.dataset.id = s.id;
  sec.dataset.state = (s.previews.find((p) => p.scan) || s.previews[0]).state;
  h.textContent = s.id;
  head.className = "row vw-head";
  del.className = "vw-del";
  del.textContent = "Delete scan";
  del.disabled = readOnly || !libWritable();
  del.onclick = () => vwDelete(s);
  head.append(...logViewButtons(s, dir), del);
  sec.append(h, head);
  const paragraph = (className, text) => {
    if (text) sec.append(Object.assign(document.createElement("p"), { className, textContent: text }));
  };
  grid.className = "vw-grid";
  let unknown = "";
  for (const look of s.previews) {
    const v = await ft("libraryTiles", { look, read_only: readOnly, writable: libWritable(), is_brief: true });
    paragraph(v.bad ? "note err" : "note", v.note);
    for (const t of v.tiles || []) grid.append(await vwFrame(look.id, t, dir));
    unknown = unknown || v.unknown;
  }
  if (grid.childElementCount) sec.append(grid);
  else if (s.previews.every((p) => p.scan)) paragraph("note vw-empty", "nothing scanned");
  paragraph("note vw-unknown", unknown);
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
async function vwBrowserFilesOf(folder) {
  const strips = [];
  for (const strip of await SD.strips()) if ((await libPlace(strip)).folder === folder) strips.push(strip);
  return strips;
}
async function vwHeldByThisBrowser(look) {
  const strips = await vwBrowserFilesOf(look.id),
    unsaved = new Set(),
    labels = new Map();
  for (const strip of strips) {
    const { id } = await libPlace(strip),
      { scan } = look.previews.find((p) => p.id === id) || {},
      isSavedFrom = (n, task, boot) =>
        !!scan && scan.frames.some((f) => f.n === n && f.raw && f.raw.task === task && f.raw.boot === boot);
    for (const [name, task, boot] of await SD.list(strip, true))
      for (const n of (await windowFrames(name)) || []) if (!isSavedFrom(n, task, boot)) {
        unsaved.add(n);
        labels.set(n, frameNumber(n, scan));
      }
  }
  return { strips, labels, unsaved: [...unsaved].sort((a, b) => a - b) };
}
function vwUnsavedText({ strips, labels, unsaved }) {
  if (!strips) return " This browser may hold frames of it that are not saved yet: they are deleted too.";
  if (!unsaved.length) return "";
  return unsaved.length === 1
    ? " This browser still has a scan of frame " + labels.get(unsaved[0]) + " that is not in the folder: it is deleted too."
    : " This browser still has scans of frames " + unsaved.map((n) => labels.get(n)).join(", ") +
      " that are not in the folder: they are deleted too.";
}
const vwBrowserFilesLeft = (s) => (e) => {
  logSay("library", "scans/" + s.id + ": its scan data was left in this browser: " + e.name + ": " + errText(e), s.previews.at(-1).id);
  return [];
};
async function vwLookBeforeDelete(folder) {
  const s = await folderLook(folder, await libFolder(folder)),
    { tasks } = await api("/api/tasks");
  for (const task of tasks) task.strip = (await libPlace(task.strip)).folder;
  const refusal = (await ft("queue", "deleteRefusal", JSON.stringify({ strips: [s.id], tasks }))).why;
  if (refusal) throw new Error(refusal);
  const isBeingDeveloped = [...workUnderWay.values()].some(({ said, scanId }) =>
    said === DEVELOPING && s.previews.some((p) => p.id === scanId));
  if (isBeingDeveloped) throw new Error(s.id + " has a frame being developed: wait until it is done");
  const held = await vwHeldByThisBrowser(s).catch((e) => {
      logSay("library", "scans/" + s.id + ": its scan data in this browser could not be read: " + e.name + ": " + errText(e), s.previews.at(-1).id);
      return { strips: null, unsaved: [] };
    }),
    files = s.frameFilesOnDisk,
    goesWithIt = [files && "its " + files + (files === 1 ? " file" : " files"),
                  s.logs && (s.logs === 1 ? "its log" : "its " + s.logs + " logs"),
                  s.focusCrops && s.focusCrops + (s.focusCrops === 1 ? " focus crop" : " focus crops")].filter(Boolean),
    named = [[s.id, ...goesWithIt.slice(0, -1)].join(", "), ...goesWithIt.slice(-1)].join(" and "),
    mayHoldMore = s.previews.some((p) => !p.scan),
    unsavedText = vwUnsavedText(held),
    what = named + " from the disk?" +
      (mayHoldMore && !files ? " A record in it cannot be read: it may hold scans this browser does not show." : "");
  return { ...s, ...held, files, mayHoldMore,
           question: goesWithIt.length || mayHoldMore || unsavedText ? "Delete " + what + unsavedText + " This cannot be undone." : "" };
}
const vwHoldsMoreThan = (now, agreed) =>
  (now.question && !agreed.question) || now.files > agreed.files || now.focusCrops > agreed.focusCrops || (now.mayHoldMore && !agreed.mayHoldMore) || (!now.strips && !!agreed.strips) ||
  now.unsaved.some((n) => !agreed.unsaved.includes(n));
const vwIsOpen = async (folder) =>
  (await isOpenFromThisLibrary(openScanId)) && (await libPlace(openScanId)).folder === folder;
async function vwLookAgreedToDelete(folder) {
  let agreed = null;
  for (;;) {
    const now = await vwLookBeforeDelete(folder);
    if (agreed && !vwHoldsMoreThan(now, agreed)) return now;
    if (now.question && !(await vwAsk(now.question))) return null;
    agreed = now;
    if (!(await vwIsOpen(folder))) continue;
    cancelStart();
    await queueChangesInTurn;
  }
}
async function vwDelete(drawn) {
  const say = $("vw-say"),
    { dir } = lib;
  let isGone = false;
  try {
    const s = await vwLookAgreedToDelete(drawn.id);
    if (!s) return;
    if (await vwIsOpen(s.id)) {
      cancelStart();
      cur = "";
    }
    const strips = s.strips || (await vwBrowserFilesOf(s.id).catch(vwBrowserFilesLeft(s)));
    await stopWritersKeepingTheBrowsersCopies("its scan is being deleted", (q) =>
      strips.includes(q.s) || s.previews.some((p) => p.id === q.s));
    await scanFlush();
    const crops = await focusCropsDiscard(s.id);
    try {
      await scanLogDiscardAnd(async () => libRemoveFolder(await lib.dir.getDirectoryHandle("scans"), s.id, s.namedFiles), s.id);
    } catch (e) {
      focusCropsKeepAfterAll(crops);
      throw e;
    }
    isGone = true;
    for (const strip of strips) await SD.removeStrip(strip).catch(vwBrowserFilesLeft(s));
    if (ls("last") === s.id) ls("last", "");
    if (vwFolderInTheAddress() === s.id) {
      history.replaceState(null, "", "#lib");
      vw.folderShown = "";
    }
    if (vwIsOnScreen()) await vwShow();
    say.textContent = [say.textContent, "deleted " + s.id].filter(Boolean).join(" · ");
  } catch (e) {
    if (!isGone && lib.dir === dir) scanNotDeletedSay(drawn.previews.at(-1).id, e, dir);
    say.textContent = "delete " + drawn.id + ": " + libErr(e);
    say.classList.add("err");
  }
}
async function vwFrame(id, tile, dir) {
  const fig = document.createElement("figure"),
    cap = document.createElement("figcaption"),
    key = id + "/" + tile.n,
    label = tile.label;
  fig.dataset.scan = id;
  fig.dataset.n = tile.n;
  fig.dataset.state = tile.state;
  let pic = null;
  if (tile.thumb && dir)
    try {
      const file = await (await libFileAt(dir, tile.thumb)).getFile();
      pic = document.createElement("img");
      pic.src = URL.createObjectURL(file);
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
    said = document.createElement("span"),
    lastWord = vw.lastWordByFrameKey.get(key);
  b.textContent = label;
  said.className = "vw-say";
  if (lastWord) {
    said.textContent = lastWord[0];
    said.classList.toggle("err", lastWord[1]);
  }
  cap.append(b);
  if (tile.trouble) cap.append(Object.assign(document.createElement("span"), { className: "vw-st", textContent: tile.trouble }));
  if (tile.edit) {
    const viewButton = document.createElement("button");
    viewButton.textContent = "View";
    viewButton.onclick = () => edOpen(id, tile.n, tile.number);
    cap.append(viewButton);
  }
  cap.append(said);
  fig.append(pic, cap);
  return fig;
}

const VW_DEVELOPED = "developed";
function vwSay(key, text, bad) {
  const shown = text === VW_DEVELOPED ? "" : text;
  vw.lastWordByFrameKey.set(key, [shown, !!bad]);
  const [id, n] = key.split("/"),
    figure = [...document.querySelectorAll("#lib figure")].find((x) => x.dataset.scan === id && x.dataset.n === n),
    wordElement = figure && figure.querySelector(".vw-say");
  scanLogMessage("library", text, id, bad);
  if (!wordElement) return;
  wordElement.textContent = shown;
  wordElement.classList.toggle("err", !!bad);
}
function vwButtons() {
  if (typeof edButtons === "function") edButtons();
}

let vwRenderQueue = Promise.resolve();
function vwRender(id, n, tell, stillWantedOrNull, askedLineOrNull = null, isDustOptional = false) {
  if (!vw.renderingFrameKey) {
    vw.renderingFrameKey = id + "/" + n;
    vwButtons();
  }
  const { dir } = lib;
  const renderWithoutDustRemovalWhereItFails = async () => {
    const whyDustFailed = await vwRenderNow(id, n, tell, dir, askedLineOrNull, { isDustOptional });
    if (whyDustFailed) await vwRenderNow(id, n, tell, dir, askedLineOrNull, { whyDustIsLeftOut: whyDustFailed });
  };
  const renderUnlessMadeMeanwhile = () => {
    if (!stillWantedOrNull || stillWantedOrNull()) return renderWithoutDustRemovalWhereItFails();
    if (tell) tell("its JPEG is already made this way: not developed again");
    return vwRedrawThenEndTheRender(id);
  };
  vwRenderQueue = vwRenderQueue.then(renderUnlessMadeMeanwhile).catch(() => {});
  return untilDone(vwRenderQueue, DEVELOPING, id);
}
async function vwCheck(scanReadAnswer, n, rawSizeBytesOrNull, outFolderNames) {
  const v = await ft("libraryFrame", { read: scanReadAnswer, n, size: rawSizeBytesOrNull, names: outFolderNames || [] });
  if (v.why) throw new Error(v.why);
  return v;
}
async function vwRenderNow(id, n, tell, library, askedLineOrNull, { isDustOptional = false, whyDustIsLeftOut = "" }) {
  const key = id + "/" + n,
    say = (m, bad) => {
      vwSay(key, m, bad);
      if (tell) tell(m, bad);
    },
    log = (text) => logSay("render", text, id),
    open = [];
  let developLine = askedLineOrNull;
  const develop = (topic, fields, linesOfTheSettings = []) => {
    developLine = scanLog(id, topic, { frame: n, ...fields }, [developLine, ...linesOfTheSettings]);
  };
  let said = "a frame",
    rendering = false,
    cleaner = null,
    isRemovingDust = false,
    written = "";
  const removingDust = async (step) => {
    isRemovingDust = true;
    const done = await step();
    isRemovingDust = false;
    return done;
  };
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
    said = "frame " + f.number;
    if (whyDustIsLeftOut) f.dust = false;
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
      recipe = { frame: n, emulsion: s.emulsion, paper: f.paper, cmyd: f.cmyd.slice(), tone: f.tone.slice(), rotate: f.rotate,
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
        log(f.raw.file + ": short read at row " + row + ": " + got + " of " + want + " bytes");
        return new Error("this frame's raw file is incomplete");
      };
    log(said + ": begin " + f.raw.file + " -> " + jpgPath + " " + layout.columns + "x" +
      layout.rows + " row " + layout.rowBytes + " bytes, dust " + (f.dust ? "on" : "off") +
      ", nr " + (f.detail.nr_sensor > 0 ? "on" : "off"));
    develop("develop.started", { file: jpgPath, columns: layout.columns, rows: layout.rows, dust: !!f.dust,
                                 noise_reduction: f.detail.nr_sensor > 0, colour: recipe.cmyd, tone: recipe.tone, paper: recipe.paper },
            linesOfThePrintUsed(id, n, { colour: recipe.cmyd, tone: recipe.tone, paper: recipe.paper }));
    for (let row = 0; row < layout.rows; row += rowsPerBand) {
      const at = layout.data + row * layout.rowBytes,
        want = Math.min(rowsPerBand, layout.rows - row) * layout.rowBytes,
        band = new Uint8Array(await raw.slice(at, at + want).arrayBuffer());
      if (band.length !== want) throw shortRead(row, band.length, want);
      const answer = await ft.t("renderMeasure", [band.buffer], band);
      if (answer.jpg.length) await jpg.put(answer.jpg);
      say("developing " + Math.floor((50 * (row + want / layout.rowBytes)) / layout.rows) + " %");
    }
    log(said + ": measure pass done in " + Math.round(performance.now() - renderStartedAt) + " ms");
    if (f.dust) {
      cleaner = await removingDust(() => {
        if (layout.rowBytes !== layout.columns * 6) {
          log(f.raw.file + ": rows of " + layout.rowBytes + " bytes, dust needs " + layout.columns * 6 + " (16-bit RGB)");
          throw new Error("dust removal cannot read this frame's raw file");
        }
        return dustCleaner(layout.columns, layout.rows, f.ppi || s.ppi, id);
      });
    }
    let left = layout.rows;
    for (let row = 0; row < layout.rows; row += rowsPerBand) {
      const at = layout.data + row * layout.rowBytes,
        want = Math.min(rowsPerBand, layout.rows - row) * layout.rowBytes,
        band = new Uint8Array(await raw.slice(at, at + want).arrayBuffer());
      if (band.length !== want) throw shortRead(row, band.length, want);
      const rows = cleaner ? await removingDust(() => cleaner.pushCopyOf(band)) : band;
      if (rows.length) {
        const answer = await ft.t("renderRows", [rows.buffer], rows);
        if (answer.jpg.length) await jpg.put(answer.jpg);
        left = answer.left;
      }
      say("developing " + (50 + Math.floor((50 * (row + want / layout.rowBytes)) / layout.rows)) + " %");
    }
    if (cleaner) await removingDust(() => cleaner.end());
    if (left) {
      log("engine still waits for " + left + " rows of " + f.raw.file);
      throw new Error("this frame's raw file is incomplete");
    }
    rendering = false;
    const e = await ft("renderEnd");
    if (!e.thumb) {
      log("renderEnd returned no thumb");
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
    log(said + ": wrote " + jpgPath + " + " + thumbPath + " with libft " + vw.libftVersion +
      " in " + Math.round(performance.now() - renderStartedAt) + " ms");
    develop("develop.done", { file: jpgPath, ms: Math.round(performance.now() - renderStartedAt) });
    say(whyDustIsLeftOut ? "developed without dust removal: " + whyDustIsLeftOut : VW_DEVELOPED);
  } catch (e) {
    if (rendering) await ft("renderAbort").catch(() => {});
    for (const stagedFile of open) await stagedFile.abort();
    const why = (e && e.message) || String(e);
    if (isRemovingDust && isDustOptional) {
      log(said + ": dust removal failed: " + why + ": developed again without it");
      return textForUser(e, "it could not run");
    }
    develop("develop.failed", { why });
    log(said + ": failed: " + why + (written ? " (" + written + ", scan.json not updated)" : ""));
    say((written ? "developed, but not recorded in the library: " : "not developed: ") +
      textForUser(e, "open the frame in the Library and press Develop"), e);
  } finally {
    if (cleaner) cleaner.free();
    await vwRedrawThenEndTheRender(id);
  }
}
async function vwRedrawWhatShows(id) {
  if (!$("vw-say") || !vwIsOnScreen()) return;
  const { folder } = await libPlace(id),
    shown = vwFolderInTheAddress();
  if (shown === folder) return vwShow();
  const redraw = vw.latestRedraw,
    cover = [...document.querySelectorAll("#lib .vw-cover")].find((c) => c.dataset.id === folder);
  if (cover) await vwCoverFill(cover, await libFolder(folder), () => redraw !== vw.latestRedraw);
}
async function vwRedrawThenEndTheRender(id) {
  await vwRedrawWhatShows(id).catch(() => {});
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
