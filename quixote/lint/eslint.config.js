// SPDX-License-Identifier: GPL-2.0-or-later
// ESLint for the page's scripts (quixote/www/*.js): the recommended rules
// and one of our own, no WebGPU fallback adapter (no CPU path behind a
// GPU step). Run from this directory: npm ci, then npx eslint.
//
// The page is classic scripts sharing one global scope (index.html loads
// them deferred, its inline script first): what one file declares at the
// top, the others use. Each file is given every other file's top-level
// names as globals, read from the files themselves, so the list never
// goes stale.
import fs from "node:fs";
import path from "node:path";
import js from "@eslint/js";
import * as espree from "espree";
import globals from "globals";

const WWW = path.resolve(import.meta.dirname, "../www");
const PARSE = { ecmaVersion: "latest", sourceType: "script" };

// the names a script declares at its top level (none when it does not
// parse: eslint then reports the syntax error in that file)
function read_top_level_names(source) {
  const names = [];
  let body = [];
  try {
    body = espree.parse(source, PARSE).body;
  } catch {
    return names;
  }
  for (const statement of body) {
    if (statement.type === "FunctionDeclaration" ||
        statement.type === "ClassDeclaration") {
      names.push(statement.id.name);
    } else if (statement.type === "VariableDeclaration") {
      for (const declarator of statement.declarations) {
        if (declarator.id.type === "Identifier") names.push(declarator.id.name);
      }
    }
  }
  return names;
}

// index.html's inline script (the one without a src)
function read_inline_script() {
  const html = fs.readFileSync(path.join(WWW, "index.html"), "utf8");
  const match = html.match(/<script>([\s\S]*?)<\/script>/);
  return match ? match[1] : "";
}

const SCRIPTS = fs.readdirSync(WWW).filter((name) => name.endsWith(".js"));
const NAMES_BY_FILE = new Map(SCRIPTS.map((name) =>
  [name, read_top_level_names(fs.readFileSync(path.join(WWW, name), "utf8"))]));
NAMES_BY_FILE.set("index.html", read_top_level_names(read_inline_script()));

// scripts that run in a worker: ftweb.js (the engine) and gpu.js (its
// importScripts) only there, stream.js in the page and as its own worker
const ENGINE_WORKER = new Set(["ftweb.js", "gpu.js"]);
const IN_WORKER = new Set([...ENGINE_WORKER, "stream.js"]);
const IN_PAGE_TOO = new Set(["stream.js"]);

// every other file in the same global scope (the page, or the engine's
// worker): its names, as globals a file may assign ("writable")
function shared_globals_for(file) {
  const shared = {};
  for (const [other, names] of NAMES_BY_FILE) {
    if (other === file) continue;
    if (ENGINE_WORKER.has(other) !== ENGINE_WORKER.has(file)) continue;
    for (const name of names) shared[name] = "writable";
  }
  for (const name of NAMES_BY_FILE.get(file)) delete shared[name];
  return shared;
}

// the browser's or the worker's globals, less the page's own top-level
// names: a top-level let or const shadows the window's property of that
// name for every script (review.js's frames is not window.frames)
function environment_globals_for(file) {
  let environment = globals.browser;
  if (IN_PAGE_TOO.has(file)) environment = { ...globals.browser, ...globals.worker };
  else if (IN_WORKER.has(file)) environment = globals.worker;
  const own = { ...environment };
  for (const names of NAMES_BY_FILE.values()) {
    for (const name of names) delete own[name];
  }
  return own;
}

// the patterns below are relative to quixote/www, wherever eslint runs
export default [
  { ...js.configs.recommended, basePath: WWW, files: ["*.js"] },
  {
    basePath: WWW,
    files: ["*.js"],
    languageOptions: { ecmaVersion: "latest", sourceType: "script" },
    rules: {
      // top-level names are the page's shared globals: used by other files
      "no-unused-vars": ["error", { vars: "local", args: "after-used",
                                    caughtErrors: "none" }],
      // no CPU path behind a GPU step: never ask WebGPU for its fallback
      // (software) adapter
      "no-restricted-syntax": ["error", {
        selector: "Property[key.name='forceFallbackAdapter']",
        message: "no WebGPU fallback adapter: a GPU step runs on the GPU or not at all",
      }, {
        selector: "Property[key.value='forceFallbackAdapter']",
        message: "no WebGPU fallback adapter: a GPU step runs on the GPU or not at all",
      }],
    },
  },
  ...SCRIPTS.map((file) => ({
    basePath: WWW,
    files: [file],
    languageOptions: {
      globals: { ...environment_globals_for(file), ...shared_globals_for(file) },
    },
  })),
];
