// SPDX-License-Identifier: GPL-2.0-or-later
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import vm from "node:vm";

const [wwwDirectory, callsPath] = process.argv.slice(2);
const replies = new Map();
globalThis.self = globalThis;
globalThis.importScripts = () => {};
globalThis.postMessage = m => replies.get(m.id)(m);
globalThis.fetch = async () => new Response(readFileSync(join(wwwDirectory, "ftweb.wasm")),
                                            { headers: { "content-type": "application/wasm" } });
vm.runInThisContext(readFileSync(join(wwwDirectory, "ftweb.js"), "utf8"), { filename: "ftweb.js" });

const argumentOrFileBytes = a => (a && typeof a === "object" && !Array.isArray(a) && a.file
                  ? new Uint8Array(readFileSync(a.file)) : a);
const replyPerCall = [];
let id = 0;
for (const c of JSON.parse(readFileSync(callsPath, "utf8"))) {
  const m = await new Promise(y => {
    replies.set(++id, y);
    self.onmessage({ data: { id, op: c.op, a: (c.a || []).map(argumentOrFileBytes) } });
  });
  if (m.err != null) {
    replyPerCall.push({ err: m.err });
    continue;
  }
  let r = m.r;
  const bytes = r instanceof Uint8Array ? r : r && (r.jpg || r.rgba);
  if (bytes && c.out) {
    writeFileSync(c.out, bytes);
    if (r.jpg) writeFileSync(c.out + ".txt", r.text);
    r = r instanceof Uint8Array ? bytes.length : Object.assign({}, r, { jpg: undefined, rgba: undefined, bytes: bytes.length });
  }
  replyPerCall.push({ r });
}
console.log(JSON.stringify(replyPerCall));
process.exit(0);
