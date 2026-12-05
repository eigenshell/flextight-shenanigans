// SPDX-License-Identifier: GPL-2.0-or-later
import { create_fiber_scheduler } from "./sc_fiber_scheduler.js";
import { create_wasi } from "./wasi_memory.js";

const SERVER_MODULE_URL = new URL("ftwebd_browser.wasm", import.meta.url);
const NO_CONNECTION = -1;
const FAKE_IMAGE_PATH = "/fake_image.raw";
const FAKE_IMAGE_PARAMETER = "image";

const waiting_messages = [];
const connections_by_server_id = new Map();
const server_ids_by_port = new Map();
let server = null;

const log_line = (stream, line) => {
  if (stream === "stderr") console.warn("scan server: " + line);
  else console.log("scan server: " + line);
};

const server_ids_of = (port) => {
  if (!server_ids_by_port.has(port)) server_ids_by_port.set(port, new Map());
  return server_ids_by_port.get(port);
};

const send_output = (server_id, pointer, length_bytes) => {
  const connection = connections_by_server_id.get(server_id);
  if (connection === undefined || connection.is_closed_by_page) return;
  const bytes = new Uint8Array(server.memory.buffer, pointer, length_bytes).slice();
  connection.port.postMessage({ data: connection.page_id, bytes }, [bytes.buffer]);
};

const forget_connection = (server_id) => {
  const connection = connections_by_server_id.get(server_id);
  if (connection === undefined) return;
  connections_by_server_id.delete(server_id);
  const server_ids = server_ids_of(connection.port);
  if (server_ids.get(connection.page_id) === server_id) server_ids.delete(connection.page_id);
  if (connection.is_closed_by_page === false) connection.port.postMessage({ close: connection.page_id });
};

const open_connection = (port, page_id) => {
  const server_id = server.exports.ftwebd_browser_connection_open();
  if (server_id === NO_CONNECTION) {
    port.postMessage({ close: page_id });
    return;
  }
  connections_by_server_id.set(server_id, { port, page_id, is_closed_by_page: false });
  server_ids_of(port).set(page_id, server_id);
};

const pass_bytes_in = (port, page_id, bytes) => {
  const server_id = server_ids_of(port).get(page_id);
  if (server_id === undefined) return;
  const length_bytes = bytes ? bytes.byteLength : 0;
  if (length_bytes === 0) return;
  const pointer = server.exports.ftwebd_browser_connection_input_space(server_id, length_bytes);
  if (pointer === 0) {
    close_from_page(port, page_id);
    return;
  }
  new Uint8Array(server.memory.buffer, pointer, length_bytes).set(new Uint8Array(bytes));
  server.exports.ftwebd_browser_connection_input_added(server_id, length_bytes);
};

const close_from_page = (port, page_id) => {
  const server_ids = server_ids_of(port);
  const server_id = server_ids.get(page_id);
  if (server_id === undefined) return;
  server_ids.delete(page_id);
  const connection = connections_by_server_id.get(server_id);
  if (connection !== undefined) connection.is_closed_by_page = true;
  server.exports.ftwebd_browser_connection_close(server_id);
};

const close_every_connection_from = (port) => {
  for (const page_id of [...server_ids_of(port).keys()]) close_from_page(port, page_id);
};

const handle_message = (port, message) => {
  if (message === null || typeof message !== "object") return;
  if (message.connect_port !== undefined) {
    listen_on(message.connect_port);
    return;
  }
  if (server === null) {
    waiting_messages.push([port, message]);
    return;
  }
  if (message.close_all === true) close_every_connection_from(port);
  else if (message.open !== undefined) open_connection(port, message.open);
  else if (message.data !== undefined) pass_bytes_in(port, message.data, message.bytes);
  else if (message.close !== undefined) close_from_page(port, message.close);
};

const listen_on = (port) => {
  port.addEventListener("message", (event) => handle_message(port, event.data));
  if (typeof port.start === "function") port.start();
};

const report_failure = (error) => {
  console.error("scan server stopped: " + (error && error.stack || error));
  for (const connection of connections_by_server_id.values()) {
    if (connection.is_closed_by_page === false) connection.port.postMessage({ close: connection.page_id });
  }
  connections_by_server_id.clear();
};

const start_server = async () => {
  const scheduler = create_fiber_scheduler({ on_error: report_failure });
  const environment = { FTIO_FAKE_DEVS: "micro-scan", FTIO_FAKE_FILM: "strip" };
  const image_name = new URL(self.location.href).searchParams.get(FAKE_IMAGE_PARAMETER);
  const image = image_name ? new Uint8Array(await (await fetch(new URL(image_name, self.location.href))).arrayBuffer()) : null;
  if (image !== null) {
    delete environment.FTIO_FAKE_FILM;
    environment.FTIO_FAKE_IMAGE = FAKE_IMAGE_PATH;
  }
  const wasi = create_wasi({ args: ["ftwebd_browser"], environment, on_output: log_line });
  if (image !== null) wasi.files.write_file(FAKE_IMAGE_PATH, image);
  const host = {
    output: (server_id, pointer, length_bytes) => send_output(server_id, pointer, length_bytes),
    closed: (server_id) => forget_connection(server_id),
  };
  const compiled = await WebAssembly.compileStreaming(fetch(SERVER_MODULE_URL));
  const instance = await WebAssembly.instantiate(compiled, { ...wasi.imports, ...scheduler.imports, ftwebd_browser: host });
  scheduler.attach(instance);
  wasi.initialize(instance);
  server = { exports: instance.exports, memory: instance.exports.memory, wasi, scheduler };
  const started = instance.exports.ftwebd_browser_start();
  if (started !== 0) throw new Error("ftwebd_browser_start returned " + started);
  for (const [port, message] of waiting_messages.splice(0)) handle_message(port, message);
};

listen_on(self);
start_server().catch((error) => {
  server = null;
  report_failure(error);
  for (const [port, message] of waiting_messages.splice(0)) {
    if (message.open !== undefined) port.postMessage({ close: message.open });
  }
});
