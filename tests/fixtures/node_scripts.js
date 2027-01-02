// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
const vm = require("vm"), crypto = require("crypto");

const EACH_SCOPE_HAS_ITS_OWN = new Set(["globalThis", "global", "process", "console", "require", "module", "exports",
  "__filename", "__dirname", "Object", "Function", "Array", "Promise", "Error", "RegExp", "String", "Number", "Boolean",
  "Symbol", "WebAssembly", "navigator"]);
const modules = new Map();
const compiledOnce = bytes => {
  const key = crypto.createHash("sha1").update(bytes).digest("hex");
  if (!modules.has(key)) modules.set(key, new WebAssembly.Module(bytes));
  return modules.get(key);
};
const streamCompiledOnce = own => async (response, imports) => {
  const module = compiledOnce(new Uint8Array(await (await response).arrayBuffer()));
  return { module, instance: new own.Instance(module, imports) };
};

let refuse = () => {};
process.on("unhandledRejection", e => refuse(e));
process.on("uncaughtException", e => refuse(e));

const run = ([script, ...args]) => new Promise(ended => {
  const said = { stdout: "", stderr: "" };
  const openPorts = [], timers = [];
  const exit = returncode => {
    for (const port of openPorts) port.close();
    timers.forEach(clearTimeout);
    ended({ returncode, ...said });
  };
  refuse = e => {
    said.stderr += e && e.stack || e;
    exit(1);
  };
  const scope = vm.createContext({});
  for (const name of Object.getOwnPropertyNames(globalThis))
    if (!EACH_SCOPE_HAS_ITS_OWN.has(name))
      Object.defineProperty(scope, name, { configurable: true, writable: true, value: globalThis[name] });
  const vmOfTheScript = { ...vm, runInThisContext: (code, options) => vm.runInContext(code, scope, options) };
  const line = values => values.join(" ") + "\n";
  Object.assign(scope, {
    MessageChannel: class extends MessageChannel {
      constructor() {
        super();
        openPorts.push(this.port1);
      }
    },
    setTimeout: (...a) => timers[timers.push(setTimeout(...a)) - 1],
    require: name => (name === "vm" ? vmOfTheScript : require(name)),
    console: { log: (...a) => { said.stdout += line(a); }, error: (...a) => { said.stderr += line(a); } },
    process: { argv: ["node", ...args], exit, stdout: { write: (text, done) => {
      said.stdout += text;
      done();
    } } },
  });
  const ownWebAssembly = vm.runInContext("WebAssembly", scope);
  ownWebAssembly.instantiateStreaming = streamCompiledOnce(ownWebAssembly);
  vm.runInContext(script, scope);
});

const untilTheClosedPortsLetGoOfTheScope = async () => {
  await new Promise(setImmediate);
  gc();
  await new Promise(setImmediate);
};

(async () => {
  for await (const line of require("readline").createInterface({ input: process.stdin })) {
    const said = await run(JSON.parse(line)).catch(e => ({ returncode: 1, stdout: "", stderr: e.stack || String(e) }));
    refuse = () => {};
    await untilTheClosedPortsLetGoOfTheScope();
    gc();
    process.stdout.write(JSON.stringify(said) + "\n");
  }
})();
