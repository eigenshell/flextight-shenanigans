// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const LIB_NO_API =
  "this browser cannot keep a library: it has no folder write API (the browser feature " +
  "that lets a page read and write a folder you pick). Use Chrome, Edge, or Chrome on Android";

const LIB_DB = "scans",
  LIB_STORE = "folders",
  LIB_KEY = "library",
  LIB_LEGACY_OUTPUT_FOLDER_KEY = "share";
const CHROME_STAGED_WRITE_SUFFIX = ".crswap";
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

const lib = { dir: null, permission: "", state: "", why: "", path: "" };
const libWritable = () => !!lib.dir && lib.permission === "granted" && lib.state === "library";
function libErr(e) {
  if (e && e.name === "NotFoundError")
    return "the folder is gone (moved, renamed or deleted outside this page): choose it again";
  if (e && e.name === "NotAllowedError") return "the browser refused access to the folder";
  if (e && e.name === "InvalidModificationError")
    return "the folder still holds files this browser does not list (raws on Android): delete it in a file manager";
  return (e && (e.message || e.name)) || String(e);
}
async function libList(dir) {
  const entries = new Map();
  for await (const [name, handle] of dir.entries()) if (!name.endsWith(CHROME_STAGED_WRITE_SUFFIX)) entries.set(name, handle);
  return entries;
}
async function libTree(dir, pathPrefix = "", filesByPath = new Map()) {
  for (const [name, handle] of await libList(dir))
    if (handle.kind === "directory") await libTree(handle, pathPrefix + name + "/", filesByPath);
    else filesByPath.set(pathPrefix + name, handle);
  return filesByPath;
}
const LIB_SCAN_INDEX_NAME = "scan.json";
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
    removalOrder = (entry) => (entry[1].kind === "directory" ? 0 : entry[0] === LIB_SCAN_INDEX_NAME ? 2 : 1);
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
function libKeepFilesPickedWithoutFolderAccess(fileList, scanIds) {
  let kept = 0;
  for (const file of fileList) {
    const parts = (file.webkitRelativePath || file.name).split("/"),
      scansAt = parts.indexOf("scans"),
      pickedOneScanFolder = scansAt < 0 && scanIds.includes(parts[0]),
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
const libPickedFileAt = (id, path) => libFilesPickedWithoutFolderAccess.get("scans/" + id + "/" + path) || null;
async function libScanFile(id, dir, path) {
  try {
    return await (await libFileAt(dir, path)).getFile();
  } catch (e) {
    const picked = libPickedFileAt(id, path);
    if (picked) return picked;
    throw e;
  }
}
function addNamedFilesTheListingHidesFromThePickedOnes(id, scan, files) {
  let hiddenAndNotPicked = false;
  for (const path of pathsScanJsonNames(scan))
    if (!files.has(path)) {
      const picked = libPickedFileAt(id, path);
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
    now = { permission: "", state: "", why: "", path: "" };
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
  lib.path = now.path || "";
  if (typeof outShow === "function") {
    outEnableScanWhenReady();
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
async function libSetPath(path) {
  const dir = lib.dir;
  if (!libWritable()) throw new Error("no library open for writing");
  const now = await libOpen(dir);
  if (now.state !== "library") throw new Error("library.json changed meanwhile: " + (now.why || now.state));
  const text = JSON.stringify(Object.assign(JSON.parse(await ft("libraryNew")), path ? { path } : {}), null, 2) + "\n",
    checked = await ft("libraryState", text);
  if (checked.state !== "library") throw new Error("library.json not written: " + checked.why);
  await libWrite(dir, "library.json", text);
  return libRefresh();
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
        if ((await libPermission(true)) !== "granted")
          return st("library: the browser refused access to the folder", 1);
        allowButton.hidden = true;
        libPermissionClickWait = null;
        st("");
        resolve();
      };
    });
  return libPermissionClickWait;
}

async function libScans(dir = lib.dir) {
  const listing = { scans: [], unknown: [] },
    scansEntry = (await libList(dir)).get("scans");
  if (!scansEntry) return listing;
  if (scansEntry.kind !== "directory") throw new Error("scans is a file, not a folder");
  for (const [id, handle] of await libList(scansEntry))
    if (handle.kind === "directory") listing.scans.push(await scanLook(id, handle));
    else listing.unknown.push("scans/" + id);
  listing.scans.sort((a, b) => (a.id < b.id ? -1 : a.id > b.id ? 1 : 0));
  listing.unknown.sort();
  return listing;
}
async function scanLook(id, dir) {
  const files = await libTree(dir),
    scanJson = files.get("scan.json"),
    look = { id, state: "broken", why: "no scan.json", scan: null, frames: [], proxy: "none",
          unknown: [], frameFilesOnDisk: files.size };
  if (!scanJson) return look;
  const engineState = await scanState(await libText(scanJson));
  look.state = engineState.state;
  look.why = engineState.why;
  look.frameFilesOnDisk = files.size - 1;
  if (engineState.state !== "ok") return look;
  look.scan = engineState.scan;
  look.frameFilesOnDisk = pathsScanJsonNames(engineState.scan).filter((p) => p !== engineState.scan.proxy && files.has(p)).length;
  look.namedFilesNotListed = addNamedFilesTheListingHidesFromThePickedOnes(id, engineState.scan, files);
  const sizes = new Map();
  for (const f of engineState.scan.frames)
    if (f.raw && files.has(f.raw.file) && !sizes.has(f.raw.file))
      sizes.set(f.raw.file, (await files.get(f.raw.file).getFile()).size);
  const v = await ft("libraryLook", { scan: engineState.scan,
                                      files: [...files.keys()].map((p) => [p, sizes.has(p) ? sizes.get(p) : null]) });
  look.proxy = v.proxy;
  look.frames = v.frames;
  look.unknown = v.unknown;
  return look;
}
const scanState = (text) => ft("scanState", text);
const scanCheck = (scan) => ft("scanCheck", JSON.stringify(scan));
async function scanName(date, dir = lib.dir) {
  const scansEntry = (await libList(dir)).get("scans"),
    names = scansEntry && scansEntry.kind === "directory" ? [...(await libList(scansEntry)).keys()] : [];
  return ft("libraryName", { date, names });
}
async function scanRead(id, dir = lib.dir) {
  const scanFolder = await (await dir.getDirectoryHandle("scans")).getDirectoryHandle(id);
  let scanJsonHandle;
  try {
    scanJsonHandle = await scanFolder.getFileHandle("scan.json");
  } catch (e) {
    if (e.name === "NotFoundError") return { state: "broken", why: "no scan.json", scan: null };
    throw e;
  }
  return scanState(await libText(scanJsonHandle));
}
const markRejectionHandledLater = (promise) => promise.catch(() => {});
const scanWriteQueues = new Map();
function scanWrite(id, scan, isNewScan) {
  const text = JSON.stringify(scan, null, 2) + "\n",
    dir = lib.dir,
    checked = ft("scanCheck", text).then((why) => {
      if (why) throw new Error("scan " + id + ": not written: " + why);
    }),
    p = (scanWriteQueues.get(id) || Promise.resolve())
      .catch(() => {})
      .then(() => checked)
      .then(() => scanPut(dir, id, text, isNewScan));
  markRejectionHandledLater(checked);
  scanWriteQueues.set(id, p);
  return p;
}
async function scanPut(dir, id, text, isNewScan) {
  const refusal = (why) => new Error("scan " + id + ": not written: " + why);
  if (!libWritable() || lib.dir !== dir) throw refusal("no library open for writing (the Library card)");
  const scans = await dir.getDirectoryHandle("scans", { create: !!isNewScan });
  if (isNewScan) {
    if ((await libList(scans)).has(id)) throw refusal("the name is taken");
    const scanFolder = await scans.getDirectoryHandle(id, { create: true });
    try {
      await scanFolder.getDirectoryHandle("raw", { create: true });
      await (await scanFolder.getDirectoryHandle("out", { create: true }))
        .getDirectoryHandle("thumbs", { create: true });
      await libWrite(scanFolder, "scan.json", text);
    } catch (e) {
      await scans.removeEntry(id, { recursive: true }).catch(() => {});
      throw refusal(libErr(e));
    }
    return;
  }
  const now = await scanRead(id, dir);
  if (now.state === "read-only") throw refusal("read only: " + now.why);
  if (now.state !== "ok") throw refusal("broken: " + now.why);
  await libWrite(await scans.getDirectoryHandle(id), "scan.json", text);
}
