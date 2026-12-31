// SPDX-License-Identifier: GPL-2.0-or-later
import fs from "node:fs";
import path from "node:path";
import js from "@eslint/js";
import * as espree from "espree";
import globals from "globals";

const WWW = path.resolve(import.meta.dirname, "../www");
const CHECKS = path.resolve(import.meta.dirname, "../checks");
const PARSE = { ecmaVersion: "latest", sourceType: "script" };

function read_top_level_names_or_none_when_unparsable(source) {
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

function read_index_html_inline_script() {
  const html = fs.readFileSync(path.join(WWW, "index.html"), "utf8");
  const match = html.match(/<script>([\s\S]*?)<\/script>/);
  return match ? match[1] : "";
}

const SCRIPTS = fs.readdirSync(WWW).filter((name) => name.endsWith(".js"));
const NAMES_BY_FILE = new Map(SCRIPTS.map((name) =>
  [name, read_top_level_names_or_none_when_unparsable(
    fs.readFileSync(path.join(WWW, name), "utf8"))]));
NAMES_BY_FILE.set("index.html",
  read_top_level_names_or_none_when_unparsable(read_index_html_inline_script()));

const ENGINE_WORKER_ONLY_SCRIPTS = new Set(["ftweb.js", "gpu.js"]);
const WORKER_SCRIPTS = new Set([...ENGINE_WORKER_ONLY_SCRIPTS, "stream.js"]);
const PAGE_AND_WORKER_SCRIPTS = new Set(["stream.js"]);

function writable_names_of_other_files_in_same_scope(file) {
  const shared = {};
  for (const [other, names] of NAMES_BY_FILE) {
    if (other === file) continue;
    if (ENGINE_WORKER_ONLY_SCRIPTS.has(other) !==
        ENGINE_WORKER_ONLY_SCRIPTS.has(file)) continue;
    for (const name of names) shared[name] = "writable";
  }
  for (const name of NAMES_BY_FILE.get(file)) delete shared[name];
  return shared;
}

function environment_globals_less_page_names(file) {
  let environment = globals.browser;
  if (PAGE_AND_WORKER_SCRIPTS.has(file)) environment = { ...globals.browser, ...globals.worker };
  else if (WORKER_SCRIPTS.has(file)) environment = globals.worker;
  const own = { ...environment };
  for (const names of NAMES_BY_FILE.values()) {
    for (const name of names) delete own[name];
  }
  return own;
}

const NATIVE_TICK_BOX =
  "no native checkbox or radio: use <button class=\"tog\" aria-pressed=\"false\"> " +
  "and toggleWire / toggleSet from toggle.js, so it looks like the page's other buttons";

const UNUSED_VARS_EXCEPT_SHARED_TOP_LEVEL = ["error", {
  vars: "local", args: "after-used", caughtErrors: "none" }];

export default [
  { ...js.configs.recommended, basePath: WWW, files: ["*.js"] },
  {
    basePath: WWW,
    files: ["*.js"],
    languageOptions: { ecmaVersion: "latest", sourceType: "script" },
    rules: {
      "no-unused-vars": UNUSED_VARS_EXCEPT_SHARED_TOP_LEVEL,
      "no-restricted-syntax": ["error", {
        selector: "Property[key.name='forceFallbackAdapter']",
        message: "no WebGPU fallback adapter: a GPU step runs on the GPU or not at all",
      }, {
        selector: "Property[key.value='forceFallbackAdapter']",
        message: "no WebGPU fallback adapter: a GPU step runs on the GPU or not at all",
      }, {
        selector: "Literal[value=/type=.?(checkbox|radio)/i]",
        message: NATIVE_TICK_BOX,
      }, {
        selector: "TemplateElement[value.raw=/type=.?(checkbox|radio)/i]",
        message: NATIVE_TICK_BOX,
      }, {
        selector: "AssignmentExpression[left.property.name='type'][right.value=/^(checkbox|radio)$/i]",
        message: NATIVE_TICK_BOX,
      }],
    },
  },
  { ...js.configs.recommended, basePath: CHECKS, files: ["**/*.mjs"] },
  {
    basePath: CHECKS,
    files: ["**/*.mjs"],
    languageOptions: { ecmaVersion: "latest", sourceType: "module", globals: { ...globals.node, EventSource: "readonly" } },
    rules: { "no-unused-vars": UNUSED_VARS_EXCEPT_SHARED_TOP_LEVEL },
  },
  ...SCRIPTS.map((file) => ({
    basePath: WWW,
    files: [file],
    languageOptions: {
      globals: {
        ...environment_globals_less_page_names(file),
        ...writable_names_of_other_files_in_same_scope(file),
      },
    },
  })),
];
