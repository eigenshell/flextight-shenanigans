// SPDX-License-Identifier: GPL-2.0-or-later
// The scan's folders and files in the library (File System Access).
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// the library's files (File System Access; one-scan-path rule 7): each
// frame's files go into the library the user picks once in card C
// (library.js keeps the folder, its permission and its state). There is
// no download and no fallback: a missing API, a refusal or a write error
// is said and returns.
async function folderHas(dir, name) {
  try {
    await dir.getFileHandle(name);
    return true;
  } catch (e) {
    if (e.name === "NotFoundError") return false;
    throw e;
  }
}
// the scan's folders in the library: {raw, out, thumbs} (scans/<id>/raw,
// out, out/thumbs; out/ is a cache, made again when missing; the scan's
// own folder is SCAN's, never made here: one removed is gone). The
// library is card C's, open and writable (after a reload: once its
// permission is allowed again, libReady), the scan open on this page
async function scanDirs(s) {
  if (typeof showDirectoryPicker !== "function") throw new Error(LIB_NO_API);
  await libReady();
  if (!outReady()) throw new Error("no library open for writing (card C)");
  await scanOpened;
  if (!scan || scanAt !== s) throw new Error("scan " + s + " is not open on this page");
  try {
    const d = await (await lib.dir.getDirectoryHandle("scans")).getDirectoryHandle(s),
      out = await d.getDirectoryHandle("out", { create: true });
    return {
      raw: await d.getDirectoryHandle("raw", { create: true }),
      out,
      thumbs: await out.getDirectoryHandle("thumbs", { create: true }),
    };
  } catch (e) {
    throw new Error("library: scans/" + s + ": " + libErr(e));
  }
}
// a frame's free base name: NN, else NN_2, NN_3 ... free in raw/ (its
// DNG) and, with the JPEG box, in out/ and out/thumbs/ (its files keep
// one name)
async function frameBase(d, n, jpg) {
  const at = jpg ? [[d.raw, ".dng"], [d.out, ".jpg"], [d.thumbs, ".jpg"]] : [[d.raw, ".dng"]];
  for (let i = 1; i <= 999; i++) {
    const b = NN(n) + (i === 1 ? "" : "_" + i);
    let taken = false;
    for (const [dir, x] of at) {
      await emptyGone(dir, b + x);
      if (await folderHas(dir, b + x)) taken = true;
    }
    if (!taken) return b;
  }
  throw new Error("library: too many " + NN(n) + " files");
}
// a reload's leftover: the old page's empty entry (a file written is
// never empty)
async function emptyGone(dir, name) {
  try {
    const g = await (await dir.getFileHandle(name)).getFile();
    if (!g.size) await dir.removeEntry(name);
  } catch (e) {}
}
// a file the scan named and names no more (a rescan's newer one is in
// scan.json now: plan Q6), removed; best effort
function scanGone(d, path) {
  const i = path.lastIndexOf("/"),
    dir = { raw: d.raw, out: d.out, "out/thumbs": d.thumbs }[path.slice(0, i)];
  if (dir) dir.removeEntry(path.slice(i + 1)).catch(() => {});
}
// one file in dir being written: {file, bytes, put, close, abort}; its
// entry made at once (create), its bytes staged until close; abort
// drops them and removes the entry: nothing left
async function fileSink(dir, file) {
  const refused = (e) => new Error("library: " + file + ": " + (e.message || e.name));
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
      await dir.removeEntry(file).catch(() => {});
    },
  };
}
