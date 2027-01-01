// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const LIB_NO_API =
  "This browser is not supported. Use a Chrome based browser.";

const LIB_DB = "scans",
  LIB_STORE = "folders",
  LIB_KEY = "library",
  LIB_LEGACY_OUTPUT_FOLDER_KEY = "share";
function libDB() {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(LIB_DB, 1);
    request.onupgradeneeded = () => request.result.createObjectStore(LIB_STORE);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}
function libGet() {
  return libDB().then((db) => new Promise((resolve, reject) => {
    const request = db.transaction(LIB_STORE, "readonly").objectStore(LIB_STORE).get(LIB_KEY);
    request.onsuccess = () => resolve(request.result || null);
    request.onerror = () => reject(request.error);
  }));
}
function libPut(handle) {
  return libDB().then((db) => new Promise((resolve, reject) => {
    const transaction = db.transaction(LIB_STORE, "readwrite"),
      store = transaction.objectStore(LIB_STORE);
    store.put(handle, LIB_KEY);
    store.delete(LIB_LEGACY_OUTPUT_FOLDER_KEY);
    transaction.oncomplete = () => resolve(handle);
    transaction.onerror = () => reject(transaction.error);
  }));
}

const lib = { dir: null, permission: "", state: "", why: "" };
const libWritable = () => !!lib.dir && lib.permission === "granted" && lib.state === "library";
function libErr(e) {
  if (e && e.name === "NotFoundError")
    return "the folder is gone (moved, renamed or deleted outside this page): choose it again";
  if (e && e.name === "NotAllowedError") return "the browser refused access to the folder";
  if (e && e.name === "InvalidModificationError")
    return "the folder still holds files this browser does not list (raws on Android): delete it in a file manager";
  if (e && e.fromEngine) return "the library's files could not be read: reload the page";
  return (e && (e.message || e.name)) || String(e);
}
const libRule = (call, facts) => ft("libraryRules", call, JSON.stringify(facts));
let libSizesAsked = null,
  libMissingAsked = null;
const libSizes = () => (libSizesAsked = libSizesAsked || libRule("sizes", {})),
  libMissingScanJson = async () => Object.assign({}, await (libMissingAsked = libMissingAsked || libRule("missing", {})));
async function libList(dir) {
  const entries = new Map();
  for await (const [name, handle] of dir.entries()) entries.set(name, handle);
  const listed = (await libRule("listed", { names: [...entries.keys()] })).names;
  return new Map(listed.map((name) => [name, entries.get(name)]));
}
async function libTree(dir, pathPrefix = "", filesByPath = new Map()) {
  for (const [name, handle] of await libList(dir))
    if (handle.kind === "directory") await libTree(handle, pathPrefix + name + "/", filesByPath);
    else filesByPath.set(pathPrefix + name, handle);
  return filesByPath;
}
async function libRemoveNamedEntry(dir, name, path, isFolder) {
  try {
    await dir.removeEntry(name);
  } catch (e) {
    const browserCannotRemoveFolders = isFolder && e.name === "TypeMismatchError";
    throw new Error(path + ": " + (browserCannotRemoveFolders
      ? "this browser deletes files but not folders (Chrome on Android): delete the folder in a file manager"
      : libErr(e)), { cause: e });
  }
}
async function libRemoveEntriesOneByOne(parent, name, path) {
  const dir = await parent.getDirectoryHandle(name),
    entries = [...(await libList(dir))],
    removalOrder = ([name, handle]) => (handle.kind === "directory" ? 0 : name.endsWith(".json") ? 2 : 1);
  entries.sort((a, b) => removalOrder(a) - removalOrder(b));
  for (const [child, handle] of entries)
    if (handle.kind === "directory") await libRemoveEntriesOneByOne(dir, child, path + "/" + child);
    else await libRemoveNamedEntry(dir, child, path + "/" + child, false);
  await libRemoveNamedEntry(parent, name, path, true);
}
async function libRemoveFilesTheListingMayHide(folder, relativePaths) {
  for (const relativePath of relativePaths) {
    const parts = relativePath.split("/");
    let dir = folder;
    try {
      for (const part of parts.slice(0, -1)) dir = await dir.getDirectoryHandle(part);
      await dir.removeEntry(parts[parts.length - 1]);
    } catch {
      continue;
    }
  }
}
async function libRemoveFolder(parent, name, relativePathsTheListingMayHide) {
  try {
    await parent.removeEntry(name, { recursive: true });
  } catch (e) {
    if (e.name !== "TypeMismatchError") throw e;
    await libRemoveFilesTheListingMayHide(await parent.getDirectoryHandle(name), relativePathsTheListingMayHide);
    await libRemoveEntriesOneByOne(parent, name, parent.name + "/" + name);
  }
}
async function libFileAt(directory, relativePath) {
  const parts = relativePath.split("/");
  for (const part of parts.slice(0, -1)) directory = await directory.getDirectoryHandle(part);
  return directory.getFileHandle(parts[parts.length - 1]);
}
function pathsScanJsonNames(scan) {
  const paths = [scan.proxy];
  for (const f of scan.frames) if (f.raw) paths.push(f.raw.file);
  for (const f of scan.frames) if (f.out) paths.push(f.out.file, f.out.thumb);
  for (const f of scan.frames) for (const earlier of f.earlier || []) paths.push(earlier);
  return paths.filter((p) => typeof p === "string" && p);
}
const libFilesPickedWithoutFolderAccess = new Map();
function libKeepFilesPickedWithoutFolderAccess(fileList, scanFolders) {
  let kept = 0;
  for (const file of fileList) {
    const parts = (file.webkitRelativePath || file.name).split("/"),
      scansAt = parts.indexOf("scans"),
      pickedOneScanFolder = scansAt < 0 && scanFolders.includes(parts[0]),
      path = scansAt >= 0 ? parts.slice(scansAt).join("/") : pickedOneScanFolder ? "scans/" + parts.join("/") : "";
    if (!path) continue;
    libFilesPickedWithoutFolderAccess.set(path, file);
    kept++;
  }
  return kept;
}
async function libFolderAccessRefusesDngNames(dir) {
  try {
    await dir.getFileHandle("any.dng");
    return false;
  } catch (e) {
    return e.name === "TypeError";
  }
}
const libPickedFileAt = (folder, path) => libFilesPickedWithoutFolderAccess.get("scans/" + folder + "/" + path) || null;
async function libScanFile(id, dir, path) {
  try {
    return await (await libFileAt(dir, path)).getFile();
  } catch (e) {
    const picked = libPickedFileAt((await libPlace(id)).folder, path);
    if (picked) return picked;
    throw e;
  }
}
function addNamedFilesTheListingHidesFromThePickedOnes(folder, scan, files) {
  let hiddenAndNotPicked = false;
  for (const path of pathsScanJsonNames(scan))
    if (!files.has(path)) {
      const picked = libPickedFileAt(folder, path);
      if (picked) files.set(path, { kind: "file", getFile: async () => picked });
      else hiddenAndNotPicked = true;
    }
  return hiddenAndNotPicked;
}
const libText = async (fileHandle) => (await fileHandle.getFile()).text();
async function libWrite(dir, name, text) {
  const writable = await (await dir.getFileHandle(name, { create: true })).createWritable();
  try {
    await writable.write(text);
    await writable.close();
  } catch (e) {
    await writable.abort().catch(() => {});
    throw e;
  }
}

async function libOpen(dir) {
  const top = await libList(dir),
    libraryJson = top.get("library.json");
  if (!libraryJson) return { state: "not-a-library", why: "no library.json in this folder", schema: 0 };
  if (libraryJson.kind !== "file")
    return { state: "broken", why: "library.json is a folder, not a file", schema: 0 };
  const engineState = await ft("libraryState", await libText(libraryJson)),
    scansEntry = top.get("scans");
  if (engineState.state === "library" && scansEntry && scansEntry.kind !== "directory")
    return { state: "broken", why: "scans is a file, not a folder", schema: engineState.schema };
  return engineState;
}
async function libRefresh() {
  const dir = lib.dir,
    now = { permission: "", state: "", why: "" };
  if (dir)
    try {
      now.permission = await dir.queryPermission({ mode: "readwrite" });
      if (now.permission === "granted") Object.assign(now, await libOpen(dir));
    } catch (e) {
      now.why = libErr(e);
    }
  const pickedAnotherMeanwhile = lib.dir !== dir;
  if (pickedAnotherMeanwhile) return lib;
  lib.permission = now.permission;
  lib.state = now.state;
  lib.why = now.why;
  if (typeof outShow === "function") {
    outEnableScanWhenReady();
    addButtonShow();
    await outShow();
  }
  return lib;
}
async function libPermission(askWithPrompt) {
  if (!lib.dir) return "";
  const options = { mode: "readwrite" };
  let permission = await lib.dir.queryPermission(options);
  if (permission !== "granted" && askWithPrompt) permission = await lib.dir.requestPermission(options).catch(() => "denied");
  if (permission === "granted") {
    if (lib.permission !== "granted" || !lib.state) await libRefresh();
  } else if (permission !== lib.permission) {
    lib.permission = permission;
    lib.state = "";
    if (typeof outShow === "function") {
      outEnableScanWhenReady();
      addButtonShow();
      await outShow();
    }
  }
  return permission;
}
async function libPick() {
  if (typeof showDirectoryPicker !== "function") throw new Error(LIB_NO_API);
  let dir;
  try {
    dir = await showDirectoryPicker({ id: "library", mode: "readwrite" });
  } catch (e) {
    throw new Error(e.name === "AbortError" ? "cancelled" : libErr(e), { cause: e });
  }
  try {
    await libPut(dir);
  } catch (e) {
    throw new Error("the browser could not remember the folder: " + libErr(e), { cause: e });
  }
  libAskPersistentStorage();
  lib.dir = dir;
  libFilesPickedWithoutFolderAccess.clear();
  return libRefresh();
}
async function libCreateOnClick() {
  const dir = lib.dir;
  if (!dir || lib.permission !== "granted") throw new Error("no folder open to make a library in");
  if ((await libOpen(dir)).state !== "not-a-library") {
    await libRefresh();
    throw new Error("this folder has a library.json already: nothing changed");
  }
  await makeScansThenTheLibraryJsonMarkerLast(dir);
  return libRefresh();
}
async function makeScansThenTheLibraryJsonMarkerLast(dir) {
  await dir.getDirectoryHandle("scans", { create: true });
  await libWrite(dir, "library.json", await ft("libraryNew"));
}
function libAskPersistentStorage() {
  if (navigator.storage && navigator.storage.persist) navigator.storage.persist().catch(() => {});
}
const libBooted = (async () => {
  try {
    lib.dir = await libGet();
  } catch (e) {
    lib.why = "the browser could not read the remembered folder: " + libErr(e);
  }
  if (lib.dir) {
    libAskPersistentStorage();
    await libRefresh();
  }
})();
let libPermissionClickWait = null;
async function libReady() {
  await libBooted;
  if (!lib.dir || (await libPermission(false)) === "granted") return;
  if (!libPermissionClickWait)
    libPermissionClickWait = new Promise((resolve) => {
      const allowButton = $("alw");
      allowButton.hidden = false;
      st("the library folder needs your permission again before the scan goes on", 1);
      allowButton.onclick = async () => {
        const allowing = actionTaken("folder.allow"),
          answer = await libPermission(true),
          refused = answer === "granted" ? undefined : "library: the browser refused access to the folder";
        if (refused) {
          allowing.notDone({ answer, refused });
          return st(refused, 1);
        }
        allowing.done({ answer });
        allowButton.hidden = true;
        libPermissionClickWait = null;
        st("");
        resolve();
      };
    });
  addButtonShow();
  return libPermissionClickWait;
}

const isSameLibrary = async (a, b) => a === b || (!!a && !!b && (await a.isSameEntry(b)));
const libReadable = () => lib.permission === "granted" && /^(library|newer)$/.test(lib.state);
const libFolder = async (folder, dir = lib.dir) => (await dir.getDirectoryHandle("scans")).getDirectoryHandle(folder);
async function libPlace(id, dir = lib.permission === "granted" ? lib.dir : null) {
  const place = await libRule("place", { id });
  if (place.folder === id || !dir) return place;
  try {
    await libFolder(id, dir);
  } catch (e) {
    if (e.name === "NotFoundError" || e.name === "TypeMismatchError") return place;
    throw e;
  }
  return libRule("place", { id, is_folder: true });
}
async function scanInWords(id) {
  const { folder, preview } = await libPlace(id).catch(() => ({ folder: id }));
  return folder === id ? id : folder + " preview " + preview;
}
async function libReadRecord(folderHandle, place) {
  let read;
  try {
    read = await scanState(await libText(await folderHandle.getFileHandle(place.record)));
  } catch (e) {
    if (e.name === "NotAllowedError") throw e;
    if (e.name !== "NotFoundError") return { state: "broken", why: place.record + ": " + libErr(e), scan: null };
    read = await libMissingScanJson();
  }
  read.why = read.why.replace("scan.json", place.record);
  return read;
}
async function libLatest(folder) {
  const handle = await libFolder(folder),
    names = [...(await libList(handle)).keys()],
    newestFirst = (await libRule("previews", { folder, names })).previews.reverse(),
    newerUnread = [];
  let newest = null;
  for (const place of newestFirst) {
    const read = { ...place, ...(await libReadRecord(handle, place)), newerUnread };
    if (read.state === "ok") return read;
    newest = newest || read;
    newerUnread.push(place.id);
  }
  return newest || { id: folder, ...(await libMissingScanJson()), newerUnread };
}
async function libNewFolder(date) {
  const scansEntry = (await libList(lib.dir)).get("scans"),
    names = scansEntry && scansEntry.kind === "directory" ? [...(await libList(scansEntry)).keys()] : [];
  return { ...(await libRule("next", { folder: await ft("libraryName", { date, names }), names: [] })), firstFrame: 1 };
}
async function libReadBelow(preview, folder) {
  const handle = await libFolder(folder),
    names = [...(await libTree(handle)).keys()],
    records = [];
  for (const place of (await libRule("previews", { folder, names })).previews) {
    const read = place.preview < preview && (await libReadRecord(handle, place));
    if (read && read.state === "ok") records.push({ ...place, ...read });
  }
  return { names, records };
}
const libFirstFrameAfter = async ({ names, records }, preview) =>
  (await libRule("first_frame", { preview, names, frames: records.flatMap((r) => r.scan.frames.flatMap((f) => [f.n, f.number])) })).first_frame;
async function libNextPreview(folder, emptiedOrNull = null) {
  const all = await libReadBelow(Infinity, folder),
    found = emptiedOrNull
      ? { names: emptiedOrNull.rest, records: all.records.filter((r) => r.id !== emptiedOrNull.id) }
      : all,
    next = await libRule("next", { folder, names: found.names });
  if ((await libPlace(next.id)).folder !== folder) throw new Error("another scan folder is named " + next.id);
  return { ...next, latest: found.records.at(-1), firstFrame: await libFirstFrameAfter(found, next.preview) };
}
async function libFirstFrame(id) {
  const place = await libPlace(id),
    { folder, preview } = place;
  if (preview === 1) return 1;
  const { scan } = await libReadRecord(await libFolder(folder), place);
  return scan?.first_frame || libFirstFrameAfter(await libReadBelow(preview, folder), preview);
}
async function libRemoveNewRecord(dir, place, isNewFolder) {
  const scans = await dir.getDirectoryHandle("scans");
  if (isNewFolder) return libRemoveFolder(scans, place.folder, []);
  return (await scans.getDirectoryHandle(place.folder)).removeEntry(place.record);
}
async function libNewestAmong(id, strips) {
  let newest = await libPlace(id);
  for (const strip of new Set(strips)) {
    const place = await libPlace(strip);
    if (place.folder === newest.folder && place.preview >= newest.preview) newest = place;
  }
  return newest.id;
}
let libIdOpened = "";
async function libOpenLatest(name) {
  await libBooted;
  const opened = { id: name, folder: name };
  if (!libReadable()) return opened;
  try {
    opened.folder = (await libPlace(name)).folder;
    opened.id = (await libLatest(opened.folder)).id;
  } catch (e) {
    logSay("library", "scans/" + name + ": " + libErr(e), opened.id);
  }
  libIdOpened = opened.id;
  return opened;
}

async function libFoldersLastNameFirst(dir = lib.dir) {
  const listing = { folders: [], unknown: [] },
    scansEntry = (await libList(dir)).get("scans");
  if (!scansEntry) return listing;
  if (scansEntry.kind !== "directory") throw new Error("scans is a file, not a folder");
  for (const [name, handle] of await libList(scansEntry))
    if (handle.kind === "directory") listing.folders.push({ name, handle });
    else listing.unknown.push("scans/" + name);
  listing.folders.sort((a, b) => (a.name < b.name ? 1 : -1));
  listing.unknown.sort();
  return listing;
}
const FOLDERS_READ_AT_ONCE = 4;
async function libEachFewAtATime(items, visit) {
  const left = [...items],
    visitUntilNoneIsLeft = async () => {
      while (left.length) await visit(left.shift());
    };
  await Promise.all(Array.from({ length: FOLDERS_READ_AT_ONCE }, visitUntilNoneIsLeft));
}
async function libPreviewsIn(folder, dir, names) {
  const places = (await libRule("previews", { folder, names })).previews,
    previews = [];
  for (const place of places.length ? places : [await libRule("place", { id: folder, is_folder: true })]) {
    const { state, why, scan } = await libReadRecord(dir, place);
    previews.push({ id: place.id, record: place.record, state, why, scan: state === "ok" ? scan : null });
  }
  return { previews, recordCount: places.length };
}
const isFrameFile = (path) => /^(raw\/(?!(preview\d*(_\d{3,})?|strip)\.dng$)|out\/)/.test(path);
function libLogNumber(name) {
  const m = /^scan(?:_([2-9]|[1-9]\d+))?\.log$/.exec(name);
  return m ? Number(m[1] || 1) : 0;
}
function libLogName(paths) {
  let best = "";
  for (const path of paths) if (libLogNumber(path) > libLogNumber(best)) best = path;
  return best;
}
async function folderLook(folder, dir) {
  const files = await libTree(dir),
    { previews, recordCount } = await libPreviewsIn(folder, dir, [...files.keys()]),
    look = { id: folder, previews: [], namedFilesNotListed: false };
  for (const { id, state, why, scan } of previews)
    look.previews.push({ id, state, why, scan, frames: [], proxy: "none", unknown: [] });
  const readable = look.previews.filter((p) => p.scan);
  for (const p of readable)
    if (addNamedFilesTheListingHidesFromThePickedOnes(folder, p.scan, files)) look.namedFilesNotListed = true;
  const named = new Set(readable.flatMap((p) => pathsScanJsonNames(p.scan))),
    unnamed = [...files.keys()].filter((path) => !named.has(path) && !previews.some((p) => p.record === path));
  look.namedFiles = [...named];
  look.logFile = libLogName([...files.keys()]);
  look.logs = [...files.keys()].filter(libLogNumber).length;
  look.focusCrops = [...files.keys()].filter((path) => path.startsWith("focus/")).length;
  look.frameFilesOnDisk = readable.length
    ? new Set([...files.keys(), ...look.namedFiles.filter((path) => path.startsWith("raw/"))].filter(isFrameFile)).size
    : files.size - recordCount - look.logs - look.focusCrops;
  for (const p of readable) {
    const sizes = new Map([...new Set(pathsScanJsonNames(p.scan)), ...(p === readable[0] ? unnamed : [])]
      .filter((path) => files.has(path)).map((path) => [path, null]));
    for (const f of p.scan.frames)
      if (f.raw && sizes.get(f.raw.file) === null)
        sizes.set(f.raw.file, (await files.get(f.raw.file).getFile()).size);
    Object.assign(p, await ft("libraryLook", { scan: p.scan, files: [...sizes] }));
  }
  return look;
}
const scanState = (text) => ft("scanState", text);
const scanCheck = (scan) => ft("scanCheck", JSON.stringify(scan));
async function scanRead(id, dir = lib.dir) {
  const place = await libPlace(id, dir);
  return libReadRecord(await libFolder(place.folder, dir), place);
}
const markRejectionHandledLater = (promise) => promise.catch(() => {});
const scanWriteQueues = new Map();
function scanReadAfterItsWrites(id, dir = lib.dir) {
  const read = (scanWriteQueues.get(id) || Promise.resolve()).catch(() => {}).then(() => scanRead(id, dir));
  scanWriteQueues.set(id, read);
  return read;
}
const UNDECIDE_ONCE_OPENED = "undecideOnceOpened";
function idsToUndecideOnceOpened() {
  try {
    return new Set(JSON.parse(ls(UNDECIDE_ONCE_OPENED) || "[]"));
  } catch (e) {
    return new Set();
  }
}
const keepToUndecideOnceOpened = (id) => ls(UNDECIDE_ONCE_OPENED, JSON.stringify([...idsToUndecideOnceOpened().add(id)]));
function forgetToUndecide(id) {
  const ids = idsToUndecideOnceOpened();
  if (ids.delete(id)) ls(UNDECIDE_ONCE_OPENED, JSON.stringify([...ids]));
}
const startsNothingWhenOpened = (scan) => scan.frames.every((f) => f.decision !== "confirmed" || f.raw);
const scanAsText = (scan) => JSON.stringify(scan, null, 2) + "\n";
function scanWrite(id, scan, isNewScan, dir = lib.dir, replacing = { created: scan && scan.created, text: scanAsText(scan) }) {
  const { created, text } = replacing,
    isUndecided = !!scan && startsNothingWhenOpened(scan),
    checked = ft("scanCheck", text).then(async (why) => {
      if (why) throw new Error("scan " + (await scanInWords(id)) + ": not written: " + why);
    }),
    p = (scanWriteQueues.get(id) || Promise.resolve())
      .catch(() => {})
      .then(() => checked)
      .then(() => scanPut(dir, id, text, isNewScan, created))
      .then(() => {
        if (isUndecided) forgetToUndecide(id);
      });
  markRejectionHandledLater(checked);
  scanWriteQueues.set(id, p);
  return p;
}
const WAITS_FOR_AN_ABORTED_WRITE_TO_UNLOCK_MS = [10, 50, 250, 1000];
async function libRemoveOnceUnlocked(dir, name, options) {
  for (let tries = 0; ; tries++)
    try {
      return await dir.removeEntry(name, options);
    } catch (e) {
      if (e.name !== "NoModificationAllowedError" || tries >= WAITS_FOR_AN_ABORTED_WRITE_TO_UNLOCK_MS.length) throw e;
      await retryPause(tries, WAITS_FOR_AN_ABORTED_WRITE_TO_UNLOCK_MS).p;
    }
}
async function scanPut(dir, id, text, isNewScan, created) {
  const refusal = async (why) => new Error("scan " + (await scanInWords(id)) + ": not written: " + why);
  if (!libWritable()) throw await refusal("no library open for writing (the Library card)");
  if (!(await isSameLibrary(lib.dir, dir))) throw await refusal("it belongs to another library");
  const place = await libPlace(id, dir),
    scans = await dir.getDirectoryHandle("scans", { create: !!isNewScan });
  if (isNewScan) {
    const entry = (await libList(scans)).get(place.folder);
    if (entry && (entry.kind !== "directory" || (await libList(entry)).has(place.record))) throw await refusal("the name is taken");
    const folder = await scans.getDirectoryHandle(place.folder, { create: true });
    try {
      await folder.getDirectoryHandle("raw", { create: true });
      await (await folder.getDirectoryHandle("out", { create: true }))
        .getDirectoryHandle("thumbs", { create: true });
      await libWrite(folder, place.record, text);
    } catch (e) {
      if (entry) await libRemoveOnceUnlocked(folder, place.record).catch(() => {});
      else await libRemoveOnceUnlocked(scans, place.folder, { recursive: true }).catch(() => {});
      throw await refusal(libErr(e));
    }
    return;
  }
  const folder = await scans.getDirectoryHandle(place.folder),
    now = await libReadRecord(folder, place);
  if (now.state === "read-only") throw await refusal("read only: " + now.why);
  if (now.state !== "ok") throw await refusal("broken: " + now.why);
  if (now.scan.created !== created) throw await refusal("this preview was replaced: open the scan again");
  await libWrite(folder, place.record, text);
}
