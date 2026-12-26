// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function folderHas(dir, name) {
  try {
    await dir.getFileHandle(name);
    return true;
  } catch (e) {
    if (e.name === "NotFoundError") return false;
    throw e;
  }
}
async function scanDirs(s) {
  if (typeof showDirectoryPicker !== "function") throw new Error(LIB_NO_API);
  await libReady();
  if (!outReady()) throw new Error("no library open for writing (the Library card)");
  await scanOpened;
  if (!(await isOpenFromThisLibrary(s))) throw new Error("scan " + (await scanInWords(s)) + " is not open on this page");
  try {
    const { folder, prefix } = await libPlace(s),
      d = await libFolder(folder),
      out = await d.getDirectoryHandle("out", { create: true });
    return {
      prefix,
      raw: await d.getDirectoryHandle("raw", { create: true }),
      out,
      thumbs: await out.getDirectoryHandle("thumbs", { create: true }),
    };
  } catch (e) {
    logSay("library", "scans/" + s + ": " + (e && (e.message || e.name)), s);
    throw new Error("the scan's folder could not be opened: " + libErr(e), { cause: e });
  }
}
async function frameBase(d, n, withJpeg) {
  const at = withJpeg ? [[d.raw, ".dng"], [d.out, ".jpg"], [d.thumbs, ".jpg"]] : [[d.raw, ".dng"]],
    c = await ft("frameNames", d.prefix, n);
  for (const b of c.names) {
    let taken = false;
    for (const [dir, x] of at) {
      await emptyLeftoverOfAReloadGone(dir, b + x);
      if (await folderHas(dir, b + x)) taken = true;
    }
    if (!taken) return b;
  }
  throw new Error(c.full);
}
async function emptyLeftoverOfAReloadGone(dir, name) {
  const g = await dir.getFileHandle(name).then((h) => h.getFile()).catch(() => null);
  if (g && !g.size) await dir.removeEntry(name).catch(() => {});
}
function scanGone(d, path) {
  const i = path.lastIndexOf("/"),
    dir = { raw: d.raw, out: d.out, "out/thumbs": d.thumbs }[path.slice(0, i)];
  return dir ? dir.removeEntry(path.slice(i + 1)).catch(() => {}) : null;
}
function libWriteRefusedText(e) {
  if (e && e.name === "QuotaExceededError") return "the disk holding the library folder is full";
  if (e && e.name === "NotFoundError") return libErr(e);
  return "the library folder refused the write: pick it again in Library";
}
const fileIsRemoved = (dir, file) =>
  dir.removeEntry(file).then(() => true, (e) => e.name === "NotFoundError");
async function fileSink(dir, file, scanIdOrUndefined) {
  const refused = (e) =>
    new Error(plainAfterLog("library", file + ": " + (e.name || "") + " " + (e.message || ""), libWriteRefusedText(e), scanIdOrUndefined), { cause: e });
  let w = null,
    bytes = 0;
  try {
    const fh = await dir.getFileHandle(file, { create: true });
    w = await fh.createWritable();
  } catch (e) {
    await dir.removeEntry(file).catch(() => {});
    throw refused(e);
  }
  return {
    file,
    get bytes() {
      return bytes;
    },
    async put(b) {
      try {
        await w.write(b);
        bytes += b.length;
      } catch (e) {
        throw refused(e);
      }
    },
    async close() {
      try {
        await w.close();
      } catch (e) {
        throw refused(e);
      }
      w = null;
    },
    async abort() {
      if (w) await w.abort().catch(() => {});
      w = null;
      return fileIsRemoved(dir, file);
    },
  };
}
