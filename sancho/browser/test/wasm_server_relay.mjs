// SPDX-License-Identifier: GPL-2.0-or-later
import { readFile } from "node:fs/promises";
import { createServer } from "node:net";
import { create_fiber_scheduler } from "../www/sc_fiber_scheduler.js";
import { create_wasi } from "../www/wasi_memory.js";

const [server_wasm_path, port_text = "0"] = process.argv.slice(2);
const NO_CONNECTION = -1;
const LOOPBACK = "127.0.0.1";
const ENVIRONMENT_PASSED_TO_THE_FAKE_SCANNER = ["FTIO_FAKE_DEVS", "FTIO_FAKE_IMAGE", "FTIO_FAKE_FILM"];

if (!server_wasm_path) {
  console.error("usage: node wasm_server_relay.mjs <ftwebd_browser.asyncified.wasm> [port]");
  process.exit(2);
}

const sockets_by_server_id = new Map();
let memory = null;

const environment = {};
for (const name of ENVIRONMENT_PASSED_TO_THE_FAKE_SCANNER) {
  if (process.env[name] !== undefined) environment[name] = process.env[name];
}
const scheduler = create_fiber_scheduler({
  on_error: (error) => {
    console.error("scan server stopped: " + (error && error.stack ? error.stack : error));
    process.exit(3);
  },
});
const wasi = create_wasi({
  args: ["ftwebd_browser"],
  environment,
  on_output: (stream, line) => (stream === "stderr" ? console.error(line) : console.log(line)),
});
const host = {
  output: (server_id, pointer, length_bytes) => {
    const socket = sockets_by_server_id.get(server_id);
    if (socket !== undefined && !socket.destroyed) socket.write(Buffer.from(new Uint8Array(memory.buffer, pointer, length_bytes)));
  },
  closed: (server_id) => {
    const socket = sockets_by_server_id.get(server_id);
    sockets_by_server_id.delete(server_id);
    if (socket !== undefined) socket.end();
  },
};
const compiled = await WebAssembly.compile(await readFile(server_wasm_path));
const instance = await WebAssembly.instantiate(compiled, { ...wasi.imports, ...scheduler.imports, ftwebd_browser: host });
scheduler.attach(instance);
wasi.initialize(instance);
memory = instance.exports.memory;
const server = instance.exports;
if (server.ftwebd_browser_start() !== 0) {
  console.error("ftwebd_browser_start failed");
  process.exit(2);
}

const relay_a_connection = (socket) => {
  socket.setNoDelay(true);
  const server_id = server.ftwebd_browser_connection_open();
  if (server_id === NO_CONNECTION) {
    socket.destroy();
    return;
  }
  sockets_by_server_id.set(server_id, socket);
  const is_ours = () => sockets_by_server_id.get(server_id) === socket;
  socket.on("data", (bytes) => {
    if (!is_ours()) return;
    const pointer = server.ftwebd_browser_connection_input_space(server_id, bytes.length);
    if (pointer === 0) {
      server.ftwebd_browser_connection_close(server_id);
      return;
    }
    new Uint8Array(memory.buffer, pointer, bytes.length).set(bytes);
    server.ftwebd_browser_connection_input_added(server_id, bytes.length);
  });
  const gone = () => {
    if (!is_ours()) return;
    sockets_by_server_id.delete(server_id);
    server.ftwebd_browser_connection_close(server_id);
  };
  socket.on("end", gone);
  socket.on("close", gone);
  socket.on("error", gone);
};

const listener = createServer(relay_a_connection);
listener.listen(Number(port_text), LOOPBACK, () => console.log("ftwebd: http://" + LOOPBACK + ":" + listener.address().port + "/"));
