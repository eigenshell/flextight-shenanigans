// SPDX-License-Identifier: GPL-2.0-or-later
// The library (notes/specs/2026-11-24-library-folder-design.md): one
// folder on this computer that holds every scan, picked once in card C
// (output.js) and remembered by this browser. Chromium only: File System
// Access is the browser feature that lets a page read and write a folder
// the user picked (Firefox and iOS have none). The folder is the only
// source of truth: IndexedDB (the browser's own small database) keeps the
// folder's handle (the browser's pointer to it) and nothing else.
//
//   <library>/library.json          {"format": "flextight-library", "schema": 1}
//   <library>/scans/<id>/scan.json  everything about one scan (scanCheck)
//                       raw/        its DNGs; out/ its JPEGs; out/thumbs/
//
// Read as found, never repaired: a broken or newer file is said and left
// as it is (no write ever goes over one); files the library does not know
// are listed, never adopted; other entries in the library's root are
// ignored, and so are Chrome's *.crswap files (a write staged, not yet
// closed). index.html loads this deferred, before output.js.
"use strict";

const LIB_FORMAT = "flextight-library";
// the newest schema of library.json and of scan.json this page reads and
// writes; a newer one: read only
const LIB_SCHEMA = 1,
  SCAN_SCHEMA = 4;
const LIB_NO_API =
  "this browser cannot keep a library: it has no folder write API (the browser feature " +
  "that lets a page read and write a folder you pick). Use Chrome, Edge, or Chrome on Android";

// ------------------------------------------- the handle, in IndexedDB
// database "scans", store "folders", the one key "library" (the old
// output folder's key "share" is dropped: the library is picked anew)
const LIB_DB = "scans",
  LIB_STORE = "folders",
  LIB_KEY = "library";
function libDB() {
  return new Promise((y, n) => {
    const r = indexedDB.open(LIB_DB, 1);
    r.onupgradeneeded = () => r.result.createObjectStore(LIB_STORE);
    r.onsuccess = () => y(r.result);
    r.onerror = () => n(r.error);
  });
}
function libGet() {
  return libDB().then((db) => new Promise((y, n) => {
    const q = db.transaction(LIB_STORE, "readonly").objectStore(LIB_STORE).get(LIB_KEY);
    q.onsuccess = () => y(q.result || null);
    q.onerror = () => n(q.error);
  }));
}
function libPut(h) {
  return libDB().then((db) => new Promise((y, n) => {
    const t = db.transaction(LIB_STORE, "readwrite"),
      s = t.objectStore(LIB_STORE);
    s.put(h, LIB_KEY);
    s.delete("share");
    t.oncomplete = () => y(h);
    t.onerror = () => n(t.error);
  }));
}

// ------------------------------------------- the library this tab has open
// dir: its handle (null: none chosen); perm: the browser's answer for
// reading and writing it ("granted"; "prompt": to be asked with a click,
// Chrome asks once after a restart unless allowed on every visit;
// "denied"); state: what libOpen found
// ("library", "not-a-library", "newer", "broken"; "": not opened); why:
// the words for a problem (also an open that failed)
const lib = { dir: null, perm: "", state: "", why: "" };
// the page writes only into an open library of its own schema
const libWritable = () => !!lib.dir && lib.perm === "granted" && lib.state === "library";
// a failure in the user's words
function libErr(e) {
  if (e && e.name === "NotFoundError")
    return "the folder is gone (moved, renamed or deleted outside this page): choose it again";
  if (e && e.name === "NotAllowedError") return "the browser refused access to the folder";
  return (e && (e.message || e.name)) || String(e);
}
// a folder's entries by name, Chrome's *.crswap left out
async function libList(dir) {
  const m = new Map();
  for await (const [n, h] of dir.entries()) if (!n.endsWith(".crswap")) m.set(n, h);
  return m;
}
// every file under dir by its path from dir ("raw/01.dng"), *.crswap left out
async function libTree(dir, at = "", m = new Map()) {
  for (const [n, h] of await libList(dir))
    if (h.kind === "directory") await libTree(h, at + n + "/", m);
    else m.set(at + n, h);
  return m;
}
const libText = async (h) => (await h.getFile()).text();
const isObject = (v) => v !== null && typeof v === "object" && !Array.isArray(v);
// a file written whole: createWritable stages the bytes beside it (a
// .crswap file) and puts them in its place at close, so a reader finds
// the old file or the new one, never half of one; a failure aborts (the
// old file stays as it was)
async function libWrite(dir, name, text) {
  const w = await (await dir.getFileHandle(name, { create: true })).createWritable();
  try {
    await w.write(text);
    await w.close();
  } catch (e) {
    await w.abort().catch(() => {});
    throw e;
  }
}

// what a folder is, only read: {state, why, schema}
//   library: library.json of this page's schema, its two keys and no more
//   not-a-library: no library.json (card C's "Create library here")
//   newer: a newer schema: read only (a newer page may have added keys)
//   broken: library.json not JSON, not this format, a key unknown or of
//     the wrong type; or scans a file
// A folder that is gone or refused throws (libErr says it)
async function libOpen(dir) {
  const top = await libList(dir),
    j = top.get("library.json"),
    bad = (why) => ({ state: "broken", why: "library.json " + why, schema: 0 });
  if (!j) return { state: "not-a-library", why: "no library.json in this folder", schema: 0 };
  if (j.kind !== "file") return bad("is a folder, not a file");
  let o;
  try {
    o = JSON.parse(await libText(j));
  } catch (e) {
    return bad("is not JSON (" + e.message + ")");
  }
  if (!isObject(o)) return bad("is not a JSON object");
  if (o.format !== LIB_FORMAT) return bad('has no "format": "' + LIB_FORMAT + '"');
  // v1 is the first schema: below it there is nothing to migrate from
  if (!Number.isInteger(o.schema) || o.schema < 1)
    return bad("has no schema (a whole number from 1)");
  if (o.schema > LIB_SCHEMA)
    return { state: "newer", schema: o.schema,
             why: "made by a newer version of this page (library schema " + o.schema +
                  ", this page knows " + LIB_SCHEMA + ")" };
  const extra = Object.keys(o).find((k) => k !== "format" && k !== "schema");
  if (extra !== undefined) return bad("has an unknown key " + JSON.stringify(extra));
  const s = top.get("scans");
  if (s && s.kind !== "directory")
    return { state: "broken", why: "scans is a file, not a folder", schema: o.schema };
  return { state: "library", why: "", schema: o.schema };
}
// the library as it is now: its permission asked (no prompt), then
// library.json read when granted; card C redrawn. Answers lib
async function libRefresh() {
  const dir = lib.dir,
    now = { perm: "", state: "", why: "" };
  if (dir)
    try {
      now.perm = await dir.queryPermission({ mode: "readwrite" });
      if (now.perm === "granted") Object.assign(now, await libOpen(dir));
    } catch (e) {
      now.why = libErr(e);
    }
  // a pick meanwhile: its own refresh says it
  if (lib.dir !== dir) return lib;
  lib.perm = now.perm;
  lib.state = now.state;
  lib.why = now.why;
  if (typeof outShow === "function") {
    outShow();
    outGate();
  }
  return lib;
}
// the library's permission (read and write). ask: in a click, Chrome's
// prompt shown when it is not granted yet; once granted the library is
// opened. -> "granted", "prompt" or "denied"
async function libPermission(ask) {
  if (!lib.dir) return "";
  const o = { mode: "readwrite" };
  let p = await lib.dir.queryPermission(o);
  if (p !== "granted" && ask) p = await lib.dir.requestPermission(o).catch(() => "denied");
  if (p === "granted") {
    if (lib.perm !== "granted" || !lib.state) await libRefresh();
  } else if (p !== lib.perm) {
    // the answer as given (a refusal said as one)
    lib.perm = p;
    lib.state = "";
    if (typeof outShow === "function") {
      outShow();
      outGate();
    }
  }
  return p;
}
// card C's Choose… (a click: the picker needs one): the folder kept in
// IndexedDB and opened. A cancel throws "cancelled": nothing changed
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
  libKeep();
  lib.dir = dir;
  return libRefresh();
}
// card C's "Create library here" (a click, never on its own): scans/,
// then library.json (the marker last: a failure between leaves a folder
// that is still not a library), only while the folder is not a library;
// nothing else in it touched
async function libCreate() {
  const dir = lib.dir;
  if (!dir || lib.perm !== "granted") throw new Error("no folder open to make a library in");
  if ((await libOpen(dir)).state !== "not-a-library") {
    await libRefresh();
    throw new Error("this folder has a library.json already: nothing changed");
  }
  await dir.getDirectoryHandle("scans", { create: true });
  await libWrite(dir, "library.json",
    JSON.stringify({ format: LIB_FORMAT, schema: LIB_SCHEMA }, null, 2) + "\n");
  return libRefresh();
}
// this site's storage (IndexedDB: the folder's handle) asked to be kept:
// a browser short of space clears storage it was not asked to keep, and
// the library would be forgotten. Its answer is the browser's (Chrome:
// by how the site is used); nothing waits for it
function libKeep() {
  if (navigator.storage && navigator.storage.persist) navigator.storage.persist().catch(() => {});
}
// the remembered library, opened at load (no prompt: a permission Chrome
// wants asked again waits for a click: after a restart, once, unless it
// was allowed on every visit)
const libBooted = (async () => {
  try {
    lib.dir = await libGet();
  } catch (e) {
    lib.why = "the browser could not read the remembered folder: " + libErr(e);
  }
  if (lib.dir) {
    libKeep();
    await libRefresh();
  }
})();
// the review's wait for the library's permission (plan decision U21):
// after a reload nothing is written, queued or scanned for a strip's work
// left until the click on "Allow the folder and go on" (the spool holds a
// running window meanwhile). No library: the writer says so itself
let libAsk = null;
async function libReady() {
  await libBooted;
  if (!lib.dir || (await libPermission(false)) === "granted") return;
  if (!libAsk)
    libAsk = new Promise((y) => {
      const b = $("alw");
      b.hidden = false;
      st("the library folder needs your permission again before the scan goes on", 1);
      b.onclick = async () => {
        if ((await libPermission(true)) !== "granted")
          return st("library: the browser refused access to the folder", 1);
        b.hidden = true;
        libAsk = null;
        st("");
        y();
      };
    });
  return libAsk;
}

// ------------------------------------------- scans
// every scan in scans/ as found, only read: {scans, unknown}; unknown:
// the files directly in scans/ (a scan is a folder). Per scan (its folder
// name is its id: renamed or moved inside scans/, still the same scan;
// one removed is simply not there, no index to clean):
//   {id, state, why, scan, frames, proxy, unknown}
//   state: "ok" (scan.json v4, or v1 to v3 read as v4), "read-only" (a
//     newer schema), "broken" (scan.json missing, not JSON or not v4: never
//     rewritten)
//   scan (ok only, else null): scan.json as read (the viewer's recipes)
//   frames (ok only): [{n, raw, out}]
//     raw: "ok", "missing", "size changed" (not scan.json's bytes; the
//     SHA-256 is checked before a render), "none" (not written yet)
//     out: "rendered" (its JPEG and thumb there), "not rendered" (none,
//     or either deleted: out/ is a cache, an edited one stays as it is)
//   proxy: the strip's balance image "ok", "missing" or "none"
//   unknown (ok only): the scan folder's files scan.json does not name,
//     by path from the scan folder: listed, never adopted
async function libScans(dir = lib.dir) {
  const r = { scans: [], unknown: [] },
    s = (await libList(dir)).get("scans");
  // no scans/ (removed by hand): no scans
  if (!s) return r;
  if (s.kind !== "directory") throw new Error("scans is a file, not a folder");
  for (const [id, h] of await libList(s))
    if (h.kind === "directory") r.scans.push(await scanLook(id, h));
    else r.unknown.push("scans/" + id);
  r.scans.sort((a, b) => (a.id < b.id ? -1 : a.id > b.id ? 1 : 0));
  r.unknown.sort();
  return r;
}
async function scanLook(id, dir) {
  const files = await libTree(dir),
    j = files.get("scan.json"),
    r = { id, state: "broken", why: "no scan.json", scan: null, frames: [], proxy: "none",
          unknown: [] };
  if (!j) return r;
  const s = scanState(await libText(j));
  r.state = s.state;
  r.why = s.why;
  if (s.state !== "ok") return r;
  r.scan = s.scan;
  const known = new Set(["scan.json"]),
    size = async (p) => (await files.get(p).getFile()).size;
  if (s.scan.proxy !== null) {
    known.add(s.scan.proxy);
    r.proxy = files.has(s.scan.proxy) ? "ok" : "missing";
  }
  for (const f of s.scan.frames) {
    let raw = "none",
      out = "not rendered";
    if (f.raw) {
      known.add(f.raw.file);
      if (!files.has(f.raw.file)) raw = "missing";
      else raw = (await size(f.raw.file)) === f.raw.bytes ? "ok" : "size changed";
    }
    if (f.out) {
      known.add(f.out.file);
      known.add(f.out.thumb);
      if (files.has(f.out.file) && files.has(f.out.thumb)) out = "rendered";
    }
    r.frames.push({ n: f.n, raw, out });
  }
  r.unknown = [...files.keys()].filter((p) => !known.has(p)).sort();
  return r;
}
// a scan.json's text as found: {state, why, scan} (scan: the object, ok only)
function scanState(text) {
  const bad = (why) => ({ state: "broken", why: "scan.json " + why, scan: null });
  let o;
  try {
    o = JSON.parse(text);
  } catch (e) {
    return bad("is not JSON (" + e.message + ")");
  }
  if (!isObject(o)) return bad("is not a JSON object");
  // v1 is the first schema: below 1 is broken
  if (!Number.isInteger(o.schema) || o.schema < 1)
    return bad("has no schema (a whole number from 1)");
  if (o.schema > SCAN_SCHEMA)
    return { state: "read-only", scan: null,
             why: "made by a newer version of this page (scan schema " + o.schema +
                  ", this page knows " + SCAN_SCHEMA + ")" };
  if (o.schema === 1) scanFromV1(o);
  if (o.schema === 2) scanFromV2(o);
  if (o.schema === 3) scanFromV3(o);
  const why = scanCheck(o);
  return why ? bad(why) : { state: "ok", why: "", scan: o };
}
// a v1 scan.json read as v2, once, in place (then on as v3 and v4,
// scanFromV2, scanFromV3; written back as v4 by the next save): v2 keeps
// the strip's measured frames (focus, spec 2026-11-25: none before) where v1 had the peek's
// focus_checked. Only what is missing is added: anything else unfit
// stays for the check to say
function scanFromV1(o) {
  if ("focus_checked" in o) delete o.focus_checked;
  if (!("focus" in o)) o.focus = null;
  o.schema = 2;
}
// a v2 scan.json read as v3, once, in place (then on as v4, scanFromV3;
// written back as v4 by the next save): v3 added dust removal per frame
// (frames[].dust) and in a JPEG's recipe (frames[].out.dust), none before. A dust-model page's
// own v2 (before the focus search's v2) has dust already and the peek's
// focus_checked where v2 has focus: that is read as v1's is. Only what
// is missing is added: anything else unfit stays for the check to say
function scanFromV2(o) {
  if ("focus_checked" in o) {
    delete o.focus_checked;
    if (!("focus" in o)) o.focus = null;
  }
  for (const f of Array.isArray(o.frames) ? o.frames : []) {
    if (!isObject(f)) continue;
    if (!("dust" in f)) f.dust = false;
    if (isObject(f.out) && !("dust" in f.out)) f.out.dust = false;
  }
  o.schema = 3;
}
// a v3 scan.json read as v4, once, in place (written back as v4 by the
// next save): v4 added the noise reduction to a JPEG's recipe
// (frames[].out.detail). A v3 JPEG was made with its frame's own
// (frames[].detail: libft's ft_share_detail since it took one, none
// before, when the page wrote 0s there). Only what is missing is added:
// anything else unfit stays for the check to say
function scanFromV3(o) {
  for (const f of Array.isArray(o.frames) ? o.frames : [])
    if (isObject(f) && isObject(f.out) && !("detail" in f.out))
      f.out.detail = isObject(f.detail) ? Object.assign({}, f.detail) : null;
  o.schema = 4;
}
// scan.json v4 (plan 2026-11-26 section 2, + the focus search, + dust
// removal, + a JPEG's noise reduction), strict:
// every key there, none unknown, each of its type. Each check answers ""
// or what does not fit, by the key's path ("frames[0].raw.bytes")
const SCAN_V4 = (() => {
  const is = (fits, what) => (v, at) => (fits(v) ? "" : at + " is not " + what);
  const orNull = (c) => (v, at) => (v === null ? "" : c(v, at));
  const oneOf = (...xs) =>
    is((v) => xs.includes(v), "one of " + xs.map((x) => JSON.stringify(x)).join(", "));
  const text = (re, what) => is((v) => typeof v === "string" && re.test(v), what);
  const INT = is(Number.isInteger, "a whole number"),
    COUNT = is((v) => Number.isInteger(v) && v >= 0, "a whole number from 0"),
    NUM = is((v) => typeof v === "number" && Number.isFinite(v), "a number"),
    STR = is((v) => typeof v === "string", "a string"),
    BOOL = is((v) => typeof v === "boolean", "true or false"),
    ROTATE = oneOf(0, 90, 180, 270);
  // a file's path from the scan folder, inside one of its folders (a name
  // not starting with a dot: no "..", nothing hidden)
  const file = (dir) =>
    text(new RegExp("^" + dir + "/(?!\\.)[^/\\\\]+$"), "a file in " + dir + "/");
  const listOf = (c, length) => (v, at) => {
    if (!Array.isArray(v)) return at + " is not a list";
    if (length !== undefined && v.length !== length) return at + " does not hold " + length;
    for (let i = 0; i < v.length; i++) {
      const w = c(v[i], at + "[" + i + "]");
      if (w) return w;
    }
    return "";
  };
  const keys = (shape) => (v, at) => {
    const to = (k) => (at ? at + "." : "") + k;
    if (!isObject(v)) return (at || "it") + " is not an object";
    for (const k of Object.keys(v)) if (!(k in shape)) return to(k) + " is an unknown key";
    for (const k in shape) {
      if (!(k in v)) return to(k) + " is missing";
      const w = shape[k](v[k], to(k));
      if (w) return w;
    }
    return "";
  };
  const CMYD = listOf(INT, 4),
    // the noise reduction (libft ft_look_detail; nr_sensor 0: none)
    DETAIL = keys({ nr_sensor: NUM, nr_chroma: NUM, nr_grain: NUM, sharpen: NUM });
  const FRAME = keys({
    n: is((v) => Number.isInteger(v) && v >= 1, "a whole number from 1"),
    decision: oneOf("pending", "confirmed", "skipped"),
    ppi: orNull(NUM),
    peek: orNull(oneOf(0, 1)),
    name: STR,
    emulsion: orNull(STR),
    cmyd: CMYD,
    rotate: ROTATE,
    // the dust taken off its JPEG (dust.js), a frame's own choice
    dust: BOOL,
    // the noise reduction its JPEG takes, a frame's own choice
    detail: DETAIL,
    focus: orNull(keys({ offset: INT, scale: NUM, source: oneOf("offset", "check", "sweep", "search"),
                         sweep: listOf(INT), stats: STR })),
    raw: orNull(keys({ file: file("raw"), bytes: COUNT,
                       sha256: text(/^[0-9a-f]{64}$/, "64 hex digits"), task: INT, boot: INT })),
    failed: orNull(STR),
    out: orNull(keys({ file: file("out"), thumb: file("out/thumbs"), libft: STR, stock: STR,
                       look: STR, cmyd: CMYD, rotate: ROTATE, dust: BOOL, detail: DETAIL })),
  });
  return keys({
    schema: oneOf(4),
    created: text(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d$/, "a time YYYY-MM-DDTHH:MM:SS"),
    versions: keys({ libft: STR, sancho: STR }),
    // the barcode as read (null: not read yet)
    holder: keys({ choice: STR, type: orNull(STR), note: STR,
                   code: orNull(text(/^([0-9A-F]{4}|none|unclear)$/,
                                     'XXXX (hex), "none" or "unclear"')) }),
    ppi: NUM,
    jpeg: BOOL,
    stock: STR,
    look: STR,
    proxy: orNull(file("raw")),
    detected: orNull(STR),
    job: orNull(STR),
    // the strip's measured frames (spec 2026-11-25 rule 6: the engine's
    // ftw_focus_strip_* text; null: none)
    focus: orNull(STR),
    frames: listOf(FRAME),
  });
})();
// a scan object against v4: "" when it fits, else what does not (also a
// frame number twice)
function scanCheck(scan) {
  const why = SCAN_V4(scan, "");
  if (why) return why;
  const seen = new Set();
  for (const f of scan.frames) {
    if (seen.has(f.n)) return "frame " + f.n + " is there twice";
    seen.add(f.n);
  }
  return "";
}
// a new scan's id (plan Q1): <date>_NNN, NNN one above the highest of
// that date among scans/ (any entry: a name in use is never given), 001
// for the day's first; date "YYYY-MM-DD" (index.html's today())
async function scanName(date, dir = lib.dir) {
  let top = 0;
  const s = (await libList(dir)).get("scans");
  if (s && s.kind === "directory")
    for (const n of (await libList(s)).keys()) {
      const m = n.match(/^(\d{4}-\d\d-\d\d)_(\d{3,})$/);
      if (m && m[1] === date) top = Math.max(top, +m[2]);
    }
  return date + "_" + String(top + 1).padStart(3, "0");
}
// a scan's scan.json, read and checked: {state, why, scan}. A scan
// folder that is not there throws
async function scanRead(id, dir = lib.dir) {
  const s = await (await dir.getDirectoryHandle("scans")).getDirectoryHandle(id);
  let h;
  try {
    h = await s.getFileHandle("scan.json");
  } catch (e) {
    if (e.name === "NotFoundError") return { state: "broken", why: "no scan.json", scan: null };
    throw e;
  }
  return scanState(await libText(h));
}
// one chain per scan id: its writes one after another, in call order
const scanChains = new Map();
// a scan's scan.json written whole (libWrite), into this tab's open,
// writable library only. The object is checked first (v4: an unfit one is
// never written) and taken as it is at the call. made: a new scan, its
// folder made with raw/ and out/thumbs/, refused when the name is taken.
// Else the scan.json there is read first and replaced only when it is ok:
// never a broken or a newer one. -> a promise; a refusal rejects with why
function scanWrite(id, scan, made) {
  const why = scanCheck(scan);
  if (why) return Promise.reject(new Error("scan " + id + ": not written: " + why));
  const text = JSON.stringify(scan, null, 2) + "\n",
    dir = lib.dir,
    p = (scanChains.get(id) || Promise.resolve())
      .catch(() => {})
      .then(() => scanPut(dir, id, text, made));
  scanChains.set(id, p);
  return p;
}
async function scanPut(dir, id, text, made) {
  const no = (why) => new Error("scan " + id + ": not written: " + why);
  if (!libWritable() || lib.dir !== dir) throw no("no library open for writing (card C)");
  const scans = await dir.getDirectoryHandle("scans", { create: !!made });
  if (made) {
    if ((await libList(scans)).has(id)) throw no("the name is taken");
    const s = await scans.getDirectoryHandle(id, { create: true });
    try {
      await s.getDirectoryHandle("raw", { create: true });
      await (await s.getDirectoryHandle("out", { create: true }))
        .getDirectoryHandle("thumbs", { create: true });
      await libWrite(s, "scan.json", text);
    } catch (e) {
      // this call's own half-made folder: gone again
      await scans.removeEntry(id, { recursive: true }).catch(() => {});
      throw no(libErr(e));
    }
    return;
  }
  const now = await scanRead(id, dir);
  if (now.state === "read-only") throw no("read only: " + now.why);
  if (now.state !== "ok") throw no("broken: " + now.why);
  await libWrite(await scans.getDirectoryHandle(id), "scan.json", text);
}
