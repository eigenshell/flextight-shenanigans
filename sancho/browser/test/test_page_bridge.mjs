// SPDX-License-Identifier: GPL-2.0-or-later
import { spawn } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, rmSync } from "node:fs";
import { createServer } from "node:net";
import { tmpdir } from "node:os";
import { basename, dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { runInThisContext } from "node:vm";
import { Worker as ThreadWorker, isMainThread, parentPort, workerData } from "node:worker_threads";
import { create_tcp_transport } from "./tcp_transport.mjs";

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "..", "..", "..");
const BRIDGE_FOLDER = join(HERE, "..", "www");
const BRIDGE_SCRIPTS = ["http_client.js", "event_source.js", "web_socket.js", "page_bridge.js"];
const SERVER = join(ROOT, "sancho", "posix", "ftwebd_simulated");
const WASM_SERVER = join(HERE, "..", "ftwebd_browser.asyncified.wasm");
const WASM_SERVER_RELAY = join(HERE, "wasm_server_relay.mjs");
const IS_THE_WASM_SERVER_CHECKED = process.argv[2] === "wasm";
const WINDOWS_SERVER = join(ROOT, "sancho", "windows", "ftwebd_simulated.exe");
const IS_THE_WINDOWS_SERVER_CHECKED = process.argv[2] === "windows";
const WWW = join(ROOT, "quixote", "www");
const SERVER_START_WAIT_MS = 20000;
const CHECK_WAIT_MS = 60000;
const SOCKET_PING_MS = 300;
const IDLE_PAST_TWO_PINGS_MS = 4 * SOCKET_PING_MS;
const RECORD = { HEAD: 1, CAL: 2, FAUL: 3, IMAGE: 4, END: 5, ERROR: 6 };
const RECORD_HEADER_BYTES = 9;
const CLOSE_RECORDS_GONE = 4410;
const WEB_SOCKET_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

const load_bridge_scripts = () => {
  for (const name of BRIDGE_SCRIPTS) runInThisContext(readFileSync(join(BRIDGE_FOLDER, name), "utf8"), { filename: name });
  return globalThis.scan_server_bridge;
};

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

const within = (promise, ms, what) =>
  new Promise((done, fail) => {
    const timer = setTimeout(() => fail(new Error("timed out: " + what)), ms);
    promise.then(
      (value) => {
        clearTimeout(timer);
        done(value);
      },
      (error) => {
        clearTimeout(timer);
        fail(error);
      }
    );
  });

const expect = (is_true, message) => {
  if (!is_true) throw new Error(message);
};

const next_event = (target, event_type, ms = CHECK_WAIT_MS) =>
  within(new Promise((done) => target.addEventListener(event_type, done, { once: true })), ms, event_type + " event");

const is_last_record_of_task = (type, body) => {
  if (type === RECORD.ERROR) return true;
  if (type !== RECORD.END) return false;
  const crop = new TextDecoder().decode(body).match(/^crop=(\d+)/);
  return !crop || Number(crop[1]) === 0;
};

const read_task_through_web_socket = (web_socket_class, socket_url, token, task_id, idle_before_close_ms) =>
  new Promise((done, fail) => {
    const socket = new web_socket_class(socket_url);
    socket.binaryType = "arraybuffer";
    const result = { records: 0, bytes: 0, types: {}, acks: 0, buffered_after_send: 0, close: null, was_open_after_idle: false };
    let next_index = 0;
    let is_ack_due = false;
    let is_ended = false;
    socket.onopen = () => {
      socket.send("hello " + token);
      socket.send("open " + task_id + " " + next_index);
      result.buffered_after_send = socket.bufferedAmount;
    };
    socket.onmessage = (event) => {
      if (typeof event.data === "string" || is_ended) return;
      const view = new DataView(event.data);
      const type = view.getUint8(0);
      const index = view.getUint32(1, true);
      const length_bytes = view.getUint32(5, true);
      if (index !== next_index || event.data.byteLength !== RECORD_HEADER_BYTES + length_bytes) {
        fail(new Error("record " + index + " out of order or torn, wanted " + next_index));
        return;
      }
      next_index = index + 1;
      result.records++;
      result.bytes += length_bytes;
      result.types[type] = (result.types[type] || 0) + 1;
      const is_last = is_last_record_of_task(type, new Uint8Array(event.data, RECORD_HEADER_BYTES));
      if (is_last) is_ended = true;
      if (is_ack_due) return;
      is_ack_due = true;
      setImmediate(async () => {
        is_ack_due = false;
        if (socket.readyState !== socket.OPEN) return;
        socket.send("ack " + task_id + " " + next_index);
        result.acks++;
        if (!is_ended) return;
        await sleep(idle_before_close_ms);
        result.was_open_after_idle = socket.readyState === socket.OPEN;
        socket.close(1000);
      });
    };
    socket.onclose = (event) => {
      result.close = { code: event.code, reason: event.reason, was_clean: event.wasClean };
      if (is_ended) done(result);
      else fail(new Error("the data socket closed before the task ended: " + event.code + " " + event.reason));
    };
  });

const run_thread_side = async () => {
  const bridge = load_bridge_scripts();
  const scope = new EventTarget();
  scope.location = new URL(workerData.bootstrap_url);
  scope.fetch = globalThis.fetch;
  parentPort.on("message", (message) => scope.dispatchEvent(new MessageEvent("message", { data: message })));
  const imported = [];
  let saw_port_message = false;
  const import_scripts = (...urls) => {
    for (const url of urls) {
      imported.push(url);
      if (BRIDGE_SCRIPTS.includes(basename(new URL(url).pathname))) continue;
      scope.addEventListener("message", (event) => {
        if (event.data && event.data.scan_server_bridge_port !== undefined) saw_port_message = true;
      });
      scope.addEventListener("message", async (event) => {
        if (event.data.op !== "open") return;
        try {
          const status = await (await scope.fetch("/api/status")).json();
          const socket_url = (scope.location.protocol === "https:" ? "wss://" : "ws://") + scope.location.host + "/api/data";
          const result = await read_task_through_web_socket(scope.WebSocket, socket_url, event.data.token, event.data.id, 0);
          parentPort.postMessage({ k: "result", result, status, imported, saw_port_message });
        } catch (error) {
          parentPort.postMessage({ k: "error", message: String(error && error.stack ? error.stack : error) });
        }
      });
    }
  };
  const bootstrap_source = readFileSync(join(BRIDGE_FOLDER, "bridge_worker.js"), "utf8");
  new Function("self", "importScripts", bootstrap_source)(scope, import_scripts);
  expect(typeof bridge.install === "function", "the bridge is loaded in the thread");
};

const server_arguments = (port_or_0) => ["--port", String(port_or_0), "--www", WWW, "--socket-ping-ms", String(SOCKET_PING_MS)];

const native_server_command = (port_or_0) => {
  if (!existsSync(SERVER)) {
    throw new Error("build it first: make -C libft && make -C sancho && make -C sancho/posix ftwebd_simulated");
  }
  return [SERVER, server_arguments(port_or_0)];
};

const wasm_server_command = (port_or_0) => {
  if (!existsSync(WASM_SERVER)) throw new Error("build it first: make -C sancho/browser (its tools: tools/site/deps.sh)");
  return [process.execPath, [WASM_SERVER_RELAY, WASM_SERVER, String(port_or_0)]];
};

const windows_server_under_wine_command = (port_or_0) => {
  if (!existsSync(WINDOWS_SERVER)) throw new Error("build it first: make -C sancho/windows (mingw-w64); run it with wine on PATH");
  const plain_http_as_the_linux_simulated_server_speaks = "--no-tls";
  return ["wine", [WINDOWS_SERVER, plain_http_as_the_linux_simulated_server_speaks, ...server_arguments(port_or_0)]];
};

const scan_server_command = (port_or_0) => {
  if (IS_THE_WASM_SERVER_CHECKED) return wasm_server_command(port_or_0);
  if (IS_THE_WINDOWS_SERVER_CHECKED) return windows_server_under_wine_command(port_or_0);
  return native_server_command(port_or_0);
};

const start_scan_server = (box, port_or_0) => {
  const [command, args] = scan_server_command(port_or_0);
  const server = spawn(command, args, {
    cwd: box,
    env: { ...process.env, FTIO_FAKE_DEVS: "micro-scan", FTIO_FAKE_IMAGE: "", FTIO_FAKE_LOG: join(box, "cdb.log") },
  });
  let seen = "";
  const port = new Promise((done, fail) => {
    const take = (chunk) => {
      seen += chunk.toString();
      const found = seen.match(/ftwebd: https?:\/\/[^:]+:(\d+)\//);
      if (found) done(Number(found[1]));
    };
    server.stdout.on("data", take);
    server.stderr.on("data", take);
    server.on("exit", (code) => fail(new Error("the scan server exited " + code + ": " + seen.slice(-500))));
  });
  return { server, port: within(port, SERVER_START_WAIT_MS, "the scan server's start") };
};

class scripted_connection {
  constructor(socket) {
    this.socket = socket;
    this.buffered = Buffer.alloc(0);
    this.waiters = [];
    this.is_ended = false;
    socket.on("data", (chunk) => {
      this.buffered = Buffer.concat([this.buffered, chunk]);
      this.wake();
    });
    socket.on("end", () => {
      this.is_ended = true;
      this.wake();
    });
    socket.on("error", () => {
      this.is_ended = true;
      this.wake();
    });
  }

  wake() {
    for (const waiter of this.waiters.splice(0)) waiter();
  }

  async wait() {
    if (this.is_ended) throw new Error("the client closed the connection");
    await new Promise((done) => this.waiters.push(done));
  }

  async read_until(delimiter) {
    for (;;) {
      const found = this.buffered.indexOf(delimiter);
      if (found >= 0) {
        const taken = this.buffered.subarray(0, found + delimiter.length);
        this.buffered = this.buffered.subarray(found + delimiter.length);
        return taken;
      }
      await this.wait();
    }
  }

  async read_exactly(length_bytes) {
    while (this.buffered.length < length_bytes) await this.wait();
    const taken = this.buffered.subarray(0, length_bytes);
    this.buffered = this.buffered.subarray(length_bytes);
    return taken;
  }

  async read_request() {
    const head = (await this.read_until("\r\n\r\n")).toString("latin1");
    const lines = head.split("\r\n");
    const headers = {};
    for (const line of lines.slice(1)) {
      const colon_at = line.indexOf(":");
      if (colon_at > 0) headers[line.slice(0, colon_at).toLowerCase()] = line.slice(colon_at + 1).trim();
    }
    const body = await this.read_exactly(Number(headers["content-length"] || 0));
    return { request_line: lines[0], headers, body, head };
  }

  async read_client_frame() {
    const start = await this.read_exactly(2);
    let length_bytes = start[1] & 0x7f;
    if (length_bytes === 126) length_bytes = (await this.read_exactly(2)).readUInt16BE(0);
    if (length_bytes === 127) length_bytes = Number((await this.read_exactly(8)).readBigUInt64BE(0));
    const is_masked = (start[1] & 0x80) !== 0;
    const mask = is_masked ? await this.read_exactly(4) : Buffer.alloc(4);
    const payload = Buffer.from(await this.read_exactly(length_bytes));
    for (let index = 0; index < payload.length; index++) payload[index] ^= mask[index % 4];
    return { is_final: (start[0] & 0x80) !== 0, opcode: start[0] & 0x0f, is_masked, payload };
  }
}

const server_frame = (opcode, payload, is_final = true) => {
  const body = Buffer.from(payload);
  const head = body.length <= 125 ? Buffer.from([0, body.length]) : Buffer.from([0, 126, body.length >> 8, body.length & 0xff]);
  head[0] = (is_final ? 0x80 : 0) | opcode;
  return Buffer.concat([head, body]);
};

const accept_key_of = (key) => {
  const digest = globalThis.scan_server_bridge.sha1_without_subtle_crypto(new TextEncoder().encode(key + WEB_SOCKET_GUID));
  return Buffer.from(digest).toString("base64");
};

const start_scripted_server = (script) =>
  new Promise((done) => {
    let connection_number = 0;
    const sockets = new Set();
    const server = createServer((socket) => {
      sockets.add(socket);
      socket.on("close", () => sockets.delete(socket));
      script(new scripted_connection(socket), ++connection_number).catch(() => socket.destroy());
    });
    server.listen(0, "127.0.0.1", () =>
      done({
        port: server.address().port,
        stop: () => {
          for (const socket of sockets) socket.destroy();
          server.close();
        },
      })
    );
  });

const fake_window_for = (port, bridge, options = {}) => {
  const passed_through = [];
  const scope = {
    location: new URL("http://127.0.0.1:" + port + "/scanner/index.html"),
    fetch: async (input, init) => {
      passed_through.push({ input, init });
      return new Response("passed through");
    },
    WebSocket: class passed_through_web_socket {
      constructor(url) {
        passed_through.push({ web_socket: url });
      }
    },
    ...options.scope,
  };
  const installed = bridge.install({ scope, transport: create_tcp_transport("127.0.0.1", port), ...options.install });
  return { scope, passed_through, installed };
};

const run_checks = async (checks) => {
  let failures = 0;
  for (const [name, check] of checks) {
    try {
      await within(check(), CHECK_WAIT_MS, name);
      console.log("ok   " + name);
    } catch (error) {
      failures++;
      console.log("FAIL " + name + ": " + (error && error.stack ? error.stack : error));
    }
  }
  return failures;
};

const native_checks = (bridge, port, box, state) => {
  const page = fake_window_for(port, bridge);
  const { scope } = page;
  const token_headers = () => ({ "X-Scanner-Token": state.token });
  const add_preview = async (strip) => {
    const response = await scope.fetch("/api/tasks", {
      method: "POST",
      headers: { ...token_headers(), "Content-Type": "application/json" },
      body: JSON.stringify({ strip, kind: "preview", name: "strip", then: "wait", holder: "24x217" }),
    });
    const answer = await response.text();
    expect(response.status === 202, "adding a preview answers 202, not " + response.status + " " + answer);
    return JSON.parse(answer).id;
  };
  const task_state = async (id) => (await (await scope.fetch("/api/tasks")).json()).tasks.find((task) => task.id === id).state;
  return [
    [
      "GET /api/status: a Content-Length answer",
      async () => {
        const response = await scope.fetch("/api/status");
        expect(response.ok && response.status === 200, "status 200");
        expect(response.headers.get("content-type") === "application/json", "a JSON content type");
        expect(response.url === "http://127.0.0.1:" + port + "/api/status", "the response url: " + response.url);
        expect(typeof (await response.json()).version === "string", "a version");
      },
    ],
    [
      "URLs that are not the scan server's pass to the original fetch and WebSocket",
      async () => {
        expect((await (await scope.fetch("ftweb.wasm")).text()) === "passed through", "the page's own file");
        await scope.fetch("http://example.invalid/api/status");
        await scope.fetch(new Request("http://127.0.0.1:" + port + "/scanner/stream.js"));
        new scope.WebSocket("ws://example.invalid/api/data");
        const passed = page.passed_through.map((entry) => entry.web_socket || String(entry.input.url || entry.input));
        expect(passed.length === 4, "four passed through: " + passed.join(" "));
        expect(passed[0] === "ftweb.wasm" && passed[3] === "ws://example.invalid/api/data", "unchanged: " + passed.join(" "));
      },
    ],
    [
      "error statuses come back as Responses that are not ok",
      async () => {
        const unclaimed = await scope.fetch("/api/tasks", { method: "POST", body: "{}", headers: { "Content-Type": "application/json" } });
        expect(!unclaimed.ok && unclaimed.status === 401 && unclaimed.statusText === "Unauthorized", "401 without a token");
        expect((await unclaimed.json()).error.includes("claim"), "the error text");
        const not_upgraded = await scope.fetch("/api/data");
        expect(not_upgraded.status === 400, "/api/data without Upgrade is 400");
        const missing = await scope.fetch("/api/nothing/here", { headers: { "X-Scanner-Token": "wrong" } });
        expect(missing.status === 403 || missing.status === 404, "a wrong token or path: " + missing.status);
      },
    ],
    [
      "GET /setup: a gzip Content-Encoding answer is decoded",
      async () => {
        const response = await scope.fetch("/setup");
        expect(response.ok && response.headers.get("content-encoding") === "gzip", "gzip");
        expect((await response.text()).toLowerCase().includes("<html"), "an HTML page after decoding");
      },
    ],
    [
      "POST /api/session claims the session",
      async () => {
        const response = await scope.fetch("/api/session", { method: "POST", headers: {} });
        const answer = await response.json();
        expect(response.ok && /^[0-9a-f]{32}$/.test(answer.token), "a token: " + JSON.stringify(answer));
        state.token = answer.token;
      },
    ],
    [
      "GET /api/tasks: a chunked answer",
      async () => {
        const response = await scope.fetch("/api/tasks", { headers: token_headers() });
        expect(response.headers.get("transfer-encoding") === "chunked", "chunked");
        expect(Array.isArray((await response.json()).tasks), "a task list");
      },
    ],
    [
      "the task EventSource opens and shows a task when one is added",
      async () => {
        const events = new scope.EventSource("/api/tasks/events?token=" + state.token);
        state.events = events;
        expect(events.readyState === scope.EventSource.CONNECTING, "connecting at first");
        await next_event(events, "open");
        expect(events.readyState === scope.EventSource.OPEN, "open");
        state.queue_snapshots = [];
        events.addEventListener("queue", (event) => state.queue_snapshots.push({ queue: JSON.parse(event.data), id: event.lastEventId }));
        const seen = new Promise((done) =>
          events.addEventListener("queue", (event) => {
            if (JSON.parse(event.data).tasks.some((task) => task.id === state.task_id)) done(event);
          })
        );
        state.task_id = await add_preview("bridge");
        const event = await within(seen, CHECK_WAIT_MS, "a queue event with the new task");
        expect(/^\d+$/.test(event.lastEventId), "a numeric event id: " + event.lastEventId);
        expect(event.origin === "http://127.0.0.1:" + port, "the event origin: " + event.origin);
      },
    ],
    [
      "the /api/data WebSocket streams the preview's records, takes acks and pings, and the task ends",
      async () => {
        const socket_url = "ws://" + scope.location.host + "/api/data";
        const result = await read_task_through_web_socket(scope.WebSocket, socket_url, state.token, state.task_id, IDLE_PAST_TWO_PINGS_MS);
        expect(result.records > 100 && result.types[RECORD.IMAGE] > 100, "image records: " + JSON.stringify(result.types));
        expect(result.types[RECORD.HEAD] >= 1 && result.types[RECORD.END] >= 1, "a head and an end record");
        expect(result.buffered_after_send > 0, "bufferedAmount counts what send queued");
        expect(result.was_open_after_idle, "pongs kept the socket open past two server pings");
        expect(result.close.was_clean && result.close.code === 1000, "a clean close: " + JSON.stringify(result.close));
        for (let tries = 0; (await task_state(state.task_id)) !== "done"; tries++) {
          expect(tries < 200, "the task reaches done");
          await sleep(50);
        }
        expect(state.queue_snapshots.some((entry) => entry.queue.tasks.some((task) => task.id === state.task_id && task.state === "done")), "the EventSource saw it done");
      },
    ],
    [
      "abort before and during a streamed body",
      async () => {
        const controller = new AbortController();
        controller.abort();
        const before = await scope.fetch("/api/status", { signal: controller.signal }).catch((error) => error);
        expect(before && before.name === "AbortError", "aborted before: " + before);
        const during_controller = new AbortController();
        const stream = await scope.fetch("/api/tasks/events", { signal: during_controller.signal });
        const reader = stream.body.getReader();
        expect(!(await reader.read()).done, "the first events arrive");
        during_controller.abort();
        let during = null;
        for (let reads = 0; during === null && reads < 100; reads++) {
          during = await reader.read().then((read) => (read.done ? "done" : null), (error) => error);
        }
        expect(during && during.name === "AbortError", "aborted during the body: " + during);
        const reason_controller = new AbortController();
        reason_controller.abort(new Error("a reason of the page's own"));
        const reason = await scope.fetch("/api/status", { signal: reason_controller.signal }).catch((error) => error);
        expect(reason.message === "a reason of the page's own", "the abort reason is what fetch rejects with");
      },
    ],
    [
      "the Worker wrapper starts the bootstrap next to the script and gives it a port to the scan server",
      async () => {
        const created = [];
        class fake_worker extends EventTarget {
          constructor(url, options) {
            super();
            this.url = url;
            this.options = options;
            this.posted = [];
            created.push(this);
          }

          postMessage(message, transfer) {
            this.posted.push({ message, transfer });
          }
        }
        const wrapped = fake_window_for(port, bridge, {
          scope: { Worker: fake_worker },
          install: { document: { baseURI: "http://127.0.0.1:" + port + "/scanner/index.html" }, bridge_folder_url: "http://127.0.0.1:" + port + "/bridge/" },
        });
        const worker = new wrapped.scope.Worker("stream.js");
        expect(worker instanceof wrapped.scope.Worker && worker instanceof fake_worker, "instanceof still holds");
        const bootstrap = new URL(worker.url);
        expect(bootstrap.pathname === "/scanner/bridge_worker.js", "the bootstrap sits next to stream.js: " + bootstrap.pathname);
        expect(bootstrap.searchParams.get("script") === "http://127.0.0.1:" + port + "/scanner/stream.js", "the script parameter");
        expect(bootstrap.searchParams.get("bridge") === "http://127.0.0.1:" + port + "/bridge/", "the bridge parameter");
        const port_message = worker.posted[0];
        const handed_port = port_message.message.scan_server_bridge_port;
        expect(handed_port && port_message.transfer[0] === handed_port, "the first message hands over a transferred port");
        const port_transport = bridge.create_message_port_transport(handed_port);
        const through_port = await bridge.fetch_from_scan_server(port_transport, wrapped.scope.location, null, "/api/status");
        expect(typeof (await through_port.json()).version === "string", "a fetch over the handed port reaches the server");
        handed_port.close();
        new wrapped.scope.Worker("module.js", { type: "module" });
        new wrapped.scope.Worker("http://example.invalid/w.js");
        expect(created[1].url === "module.js" && created[2].url === "http://example.invalid/w.js", "module and cross-origin workers pass through");
        const lazy_scope = { location: new URL("http://127.0.0.1:" + port + "/scanner/index.html"), fetch: async () => new Response(""), Worker: fake_worker };
        const created_before = created.length;
        bridge.install({ scope: lazy_scope, worker_url: "server_worker.js", document: { baseURI: lazy_scope.location.href }, bridge_folder_url: lazy_scope.location.href });
        expect(created.length === created_before, "the server worker starts only when needed");
        lazy_scope.fetch("/api/status").catch(() => null);
        await sleep(20);
        const server_worker = created[created_before];
        expect(server_worker.url === "server_worker.js", "the server worker started on the first fetch");
        expect(server_worker.posted[0].message.open === 1 && server_worker.posted[1].message.data === 1, "open then data for connection 1");
        expect(new TextDecoder().decode(server_worker.posted[1].message.bytes).startsWith("GET /api/status HTTP/1.1\r\n"), "the request bytes");
        new lazy_scope.Worker("stream.js");
        const connect_message = server_worker.posted.find((entry) => entry.message.connect_port);
        expect(connect_message && connect_message.transfer[0] === connect_message.message.connect_port, "the server worker gets {connect_port} for the stream worker");
        connect_message.message.connect_port.close();
        created.at(-1).posted[0].message.scan_server_bridge_port.close();
      },
    ],
    [
      "the worker flavour in a thread: bootstrap, port, relay, WebSocket like stream.js",
      async () => {
        const id = await add_preview("bridge_worker");
        class thread_worker extends EventTarget {
          constructor(url) {
            super();
            this.thread = new ThreadWorker(fileURLToPath(import.meta.url), { workerData: { bootstrap_url: new URL(url, "http://127.0.0.1:" + port + "/").href } });
            this.thread.on("message", (message) => this.dispatchEvent(new MessageEvent("message", { data: message })));
            this.thread.on("error", (error) => this.dispatchEvent(new MessageEvent("message", { data: { k: "error", message: String(error.stack) } })));
          }

          postMessage(message, transfer) {
            this.thread.postMessage(message, transfer);
          }
        }
        const threaded = fake_window_for(port, bridge, {
          scope: { Worker: thread_worker },
          install: { document: { baseURI: "http://127.0.0.1:" + port + "/scanner/index.html" }, bridge_folder_url: "http://127.0.0.1:" + port + "/scanner/" },
        });
        const worker = new threaded.scope.Worker("stream.js");
        try {
          const answer = new Promise((done) => worker.addEventListener("message", (event) => done(event.data), { once: true }));
          worker.postMessage({ op: "open", id, token: state.token });
          const message = await within(answer, CHECK_WAIT_MS, "the thread's answer");
          expect(message.k === "result", "the thread read the task: " + message.message);
          expect(!message.saw_port_message, "the bootstrap kept the port message from the script");
          expect(message.imported.length === 5 && message.imported[4].endsWith("/scanner/stream.js"), "the bootstrap imported the bridge then the script");
          expect(message.result.types[RECORD.IMAGE] > 100 && message.result.close.was_clean, "records and a clean close in the thread");
          expect(typeof message.status.version === "string", "fetch in the thread");
        } finally {
          await worker.thread.terminate();
        }
      },
    ],
    [
      "the server going away: the EventSource reconnects, the WebSocket closes 1006, fetch rejects",
      async () => {
        const socket = new scope.WebSocket("ws://" + scope.location.host + "/api/data");
        await next_event(socket, "open");
        socket.send("hello " + state.token);
        const socket_closed = next_event(socket, "close");
        const events_error = next_event(state.events, "error");
        state.server.kill("SIGKILL");
        const close_event = await socket_closed;
        expect(close_event.code === 1006 && !close_event.wasClean, "an abnormal close: " + close_event.code);
        await events_error;
        expect(state.events.readyState === scope.EventSource.CONNECTING, "the EventSource is reconnecting");
        state.events.close();
        expect(state.events.readyState === scope.EventSource.CLOSED, "closed");
        const failed = await scope.fetch("/api/status").catch((error) => error);
        expect(failed instanceof TypeError, "a network error is a TypeError: " + failed);
      },
    ],
  ];
};

const scripted_checks = (bridge) => [
  [
    "request bytes: method, target, Host, headers and bodies as fetch encodes them",
    async () => {
      const requests = [];
      const scripted = await start_scripted_server(async (connection) => {
        requests.push(await connection.read_request());
        connection.socket.end("HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n");
      });
      try {
        const { scope } = fake_window_for(scripted.port, bridge);
        const form = new FormData();
        form.append("field", "value");
        const bodies = [
          ["a string", "text/plain;charset=UTF-8", "a string"],
          [new URLSearchParams({ a: "1", b: "x y" }), "application/x-www-form-urlencoded;charset=UTF-8", "a=1&b=x+y"],
          [new Blob(["blob bytes"], { type: "application/x-test" }), "application/x-test", "blob bytes"],
          [new Uint8Array([1, 2, 3]).buffer, null, "\u0001\u0002\u0003"],
          [form, "multipart/form-data", 'name="field"'],
        ];
        for (const [body] of bodies) {
          const response = await scope.fetch("/api/echo?x=1&y=%20", { method: "PUT", body, headers: { "X-Scanner-Token": "abc" } });
          expect(response.status === 204 && response.body === null, "204 has no body");
        }
        await scope.fetch("/setup/microcode", { method: "POST" });
        bodies.forEach(([, content_type, text], index) => {
          const request = requests[index];
          expect(request.request_line === "PUT /api/echo?x=1&y=%20 HTTP/1.1", "the request line: " + request.request_line);
          expect(request.headers.host === "127.0.0.1:" + scripted.port, "Host");
          expect(request.headers["x-scanner-token"] === "abc", "the token header");
          expect(request.headers.connection === "close", "Connection: close");
          expect(Number(request.headers["content-length"]) === request.body.length, "Content-Length matches");
          if (content_type) expect((request.headers["content-type"] || "").startsWith(content_type), "content type " + request.headers["content-type"]);
          expect(request.body.toString("latin1").includes(text), "the body " + request.body.toString("latin1"));
        });
        expect(requests[5].headers["content-length"] === "0" && requests[5].request_line.startsWith("POST /setup/microcode "), "an empty POST has Content-Length: 0");
      } finally {
        scripted.stop();
      }
    },
  ],
  [
    "answers framed by close, by chunks split byte by byte, and a redirect",
    async () => {
      const scripted = await start_scripted_server(async (connection) => {
        const request = await connection.read_request();
        if (request.request_line.startsWith("GET /api/close-delimited")) {
          connection.socket.end("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nuntil the end");
          return;
        }
        if (request.request_line.startsWith("GET /api/moved")) {
          connection.socket.end("HTTP/1.1 302 Found\r\nLocation: /api/chunked\r\nContent-Length: 0\r\n\r\n");
          return;
        }
        const answer = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5;name=value\r\nhello\r\n7\r\n, world\r\n0\r\nTrailer: x\r\n\r\n";
        for (const character of answer) {
          connection.socket.write(character);
          await sleep(1);
        }
        connection.socket.end();
      });
      try {
        const { scope } = fake_window_for(scripted.port, bridge);
        expect((await (await scope.fetch("/api/close-delimited")).text()) === "until the end", "a close-delimited body");
        expect((await (await scope.fetch("/api/chunked")).text()) === "hello, world", "a chunked body");
        const moved = await scope.fetch("/api/moved");
        expect(moved.redirected && moved.url.endsWith("/api/chunked") && (await moved.text()) === "hello, world", "a followed redirect");
      } finally {
        scripted.stop();
      }
    },
  ],
  [
    "abrupt closes: no answer, a short body, a cut chunk",
    async () => {
      const scripted = await start_scripted_server(async (connection) => {
        const request = await connection.read_request();
        if (request.request_line.startsWith("GET /api/nothing")) connection.socket.destroy();
        if (request.request_line.startsWith("GET /api/short")) connection.socket.end("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nabc");
        if (request.request_line.startsWith("GET /api/cut")) connection.socket.end("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nab");
        if (request.request_line.startsWith("GET /api/head")) connection.socket.end("HTTP/1.1 200 OK\r\nContent-Le");
        if (request.request_line.startsWith("GET /api/reset")) {
          connection.socket.resetAndDestroy();
        }
      });
      try {
        const { scope } = fake_window_for(scripted.port, bridge);
        for (const path of ["/api/nothing", "/api/head", "/api/reset"]) {
          const error = await scope.fetch(path).catch((caught) => caught);
          expect(error instanceof TypeError, path + " rejects with a TypeError: " + error);
        }
        for (const path of ["/api/short", "/api/cut"]) {
          const response = await scope.fetch(path);
          const error = await response.text().catch((caught) => caught);
          expect(error instanceof TypeError, path + ": reading the body fails: " + error);
        }
      } finally {
        scripted.stop();
      }
    },
  ],
  [
    "EventSource: fields, retry, Last-Event-ID on reconnect, giving up on a 503",
    async () => {
      const last_event_ids = [];
      const scripted = await start_scripted_server(async (connection, connection_number) => {
        const request = await connection.read_request();
        last_event_ids.push(request.headers["last-event-id"]);
        expect(request.headers.accept === "text/event-stream", "Accept: text/event-stream");
        if (connection_number === 1) {
          connection.socket.write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n");
          const stream = "﻿retry: 30\nid: 7\nevent: queue\ndata: a\r\ndata:b\r\n\r: a comment\n\ndata: plain\r\n\r\nid\n\ndata: never dispatched";
          for (const piece of stream.match(/[\s\S]{1,3}/g)) {
            connection.socket.write(piece);
            await sleep(1);
          }
          connection.socket.end();
          return;
        }
        connection.socket.end("HTTP/1.1 503 Service Unavailable\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}");
      });
      try {
        const { scope } = fake_window_for(scripted.port, bridge);
        const events = new scope.EventSource("/api/tasks/events");
        const seen = [];
        const errors = [];
        events.addEventListener("queue", (event) => seen.push(["queue", event.data, event.lastEventId]));
        events.onmessage = (event) => seen.push(["message", event.data, event.lastEventId]);
        const gave_up = new Promise((done) => {
          events.onerror = () => {
            errors.push(events.readyState);
            if (events.readyState === scope.EventSource.CLOSED) done();
          };
        });
        await within(gave_up, CHECK_WAIT_MS, "the EventSource gives up");
        expect(JSON.stringify(seen) === JSON.stringify([["queue", "a\nb", "7"], ["message", "plain", "7"]]), "events: " + JSON.stringify(seen));
        expect(JSON.stringify(errors) === JSON.stringify([0, 2]), "error while reconnecting, then closed: " + JSON.stringify(errors));
        expect(last_event_ids[0] === undefined && last_event_ids[1] === undefined, "the id reset by an empty id field: " + JSON.stringify(last_event_ids));
      } finally {
        scripted.stop();
      }
    },
  ],
  [
    "WebSocket: fragments, pings between them, long frames byte by byte, masking, a server close",
    async () => {
      const heard = {};
      const scripted = await start_scripted_server(async (connection) => {
        const request = await connection.read_request();
        heard.request = request;
        connection.socket.write(
          "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
            accept_key_of(request.headers["sec-websocket-key"]) +
            "\r\n\r\n" +
            ""
        );
        connection.socket.write(server_frame(0x1, "hel", false));
        connection.socket.write(server_frame(0x9, "ping payload"));
        connection.socket.write(server_frame(0x0, "lo", true));
        const long_frame = server_frame(0x2, new Uint8Array(300).map((_, index) => index & 0xff));
        for (const byte of long_frame) connection.socket.write(Buffer.from([byte]));
        heard.pong = await connection.read_client_frame();
        heard.text = await connection.read_client_frame();
        connection.socket.write(server_frame(0x8, Buffer.concat([Buffer.from([CLOSE_RECORDS_GONE >> 8, CLOSE_RECORDS_GONE & 0xff]), Buffer.from("gone")])));
        heard.close = await connection.read_client_frame();
        connection.socket.end();
      });
      try {
        const { scope } = fake_window_for(scripted.port, bridge);
        const socket = new scope.WebSocket("/api/data");
        expect(socket.url === "ws://127.0.0.1:" + scripted.port + "/api/data", "the URL becomes ws: " + socket.url);
        let threw = false;
        try {
          socket.send("too early");
        } catch (error) {
          threw = error.name === "InvalidStateError";
        }
        expect(threw, "InvalidStateError while connecting");
        const messages = [];
        socket.onmessage = (event) => {
          messages.push(event.data);
          if (messages.length === 2) socket.send("hi there");
        };
        const closed = next_event(socket, "close");
        await next_event(socket, "open");
        expect(socket.readyState === scope.WebSocket.OPEN && socket.protocol === "" && socket.extensions === "", "open");
        const close_event = await closed;
        expect(messages[0] === "hello", "a reassembled text message: " + messages[0]);
        expect(messages[1] instanceof Blob && messages[1].size === 300, "a Blob for binaryType blob");
        const bytes = new Uint8Array(await messages[1].arrayBuffer());
        expect(bytes[299] === 299 % 256, "the long frame's bytes");
        expect(heard.request.headers["sec-websocket-version"] === "13" && heard.request.headers.upgrade === "websocket", "the handshake headers");
        expect(heard.pong.opcode === 0xa && heard.pong.payload.toString() === "ping payload" && heard.pong.is_masked, "a masked pong with the ping's payload");
        expect(heard.text.opcode === 0x1 && heard.text.payload.toString() === "hi there", "a masked text frame");
        expect(heard.close.opcode === 0x8 && heard.close.payload.readUInt16BE(0) === CLOSE_RECORDS_GONE, "the close code echoed");
        expect(close_event.wasClean && close_event.code === CLOSE_RECORDS_GONE && close_event.reason === "gone", "a clean close with the server's code: " + close_event.code);
        expect(socket.readyState === scope.WebSocket.CLOSED, "closed");
      } finally {
        scripted.stop();
      }
    },
  ],
  [
    "WebSocket failures: a wrong accept key, a refusal, an abrupt end, a close while connecting",
    async () => {
      const scripted = await start_scripted_server(async (connection) => {
        const request = await connection.read_request();
        const target = request.request_line.split(" ")[1];
        if (target === "/api/data?wrong") {
          connection.socket.end("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: AAAA\r\n\r\n");
        } else if (target === "/api/data?refused") {
          connection.socket.end("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        } else {
          connection.socket.write(
            "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
              accept_key_of(request.headers["sec-websocket-key"]) +
              "\r\n\r\n"
          );
          await sleep(50);
          connection.socket.destroy();
        }
      });
      try {
        const { scope } = fake_window_for(scripted.port, bridge);
        for (const query of ["wrong", "refused"]) {
          const socket = new scope.WebSocket("/api/data?" + query);
          const order = [];
          socket.onerror = () => order.push("error");
          socket.onopen = () => order.push("open");
          const close_event = await next_event(socket, "close");
          expect(JSON.stringify(order) === '["error"]' && close_event.code === 1006 && !close_event.wasClean, query + ": error then close 1006: " + order);
        }
        const dropped = new scope.WebSocket("/api/data?drop");
        let dropped_error = false;
        dropped.onerror = () => (dropped_error = true);
        await next_event(dropped, "open");
        const dropped_close = await next_event(dropped, "close");
        expect(dropped_close.code === 1006 && !dropped_close.wasClean && !dropped_error, "an abrupt end closes 1006");
        const early = new scope.WebSocket("/api/data?drop");
        early.close();
        expect(early.readyState === scope.WebSocket.CLOSING, "closing while connecting");
        const early_close = await next_event(early, "close");
        expect(early_close.code === 1006 && early.readyState === scope.WebSocket.CLOSED, "a close while connecting ends 1006");
        let invalid_code = null;
        try {
          dropped.close(1001);
        } catch (error) {
          invalid_code = error.name;
        }
        expect(invalid_code === "InvalidAccessError", "close codes are 1000 or 3000 to 4999");
      } finally {
        scripted.stop();
      }
    },
  ],
  [
    "the worker bootstrap keeps the port message from the script and refuses a foreign script",
    async () => {
      const scope = new EventTarget();
      scope.location = new URL("http://127.0.0.1:1/scanner/bridge_worker.js?script=http%3A%2F%2Fexample.invalid%2Fevil.js&bridge=%2Fscanner%2F");
      let error = null;
      try {
        new Function("self", "importScripts", readFileSync(join(BRIDGE_FOLDER, "bridge_worker.js"), "utf8"))(scope, () => {});
      } catch (caught) {
        error = caught;
      }
      expect(error instanceof TypeError && error.message.includes("same-origin script"), "a script from another origin is refused: " + error);
    },
  ],
  [
    "SHA-1 without SubtleCrypto matches SubtleCrypto",
    async () => {
      for (const text of ["", "abc", "x".repeat(55), "y".repeat(64), "z".repeat(1000)]) {
        const bytes = new TextEncoder().encode(text);
        const subtle = Buffer.from(await crypto.subtle.digest("SHA-1", bytes)).toString("hex");
        const own = Buffer.from(bridge.sha1_without_subtle_crypto(bytes)).toString("hex");
        expect(subtle === own, "SHA-1 of " + text.length + " bytes");
      }
    },
  ],
];

const main = async () => {
  const bridge = load_bridge_scripts();
  let failures = await run_checks(scripted_checks(bridge));
  const box = mkdtempSync(join(tmpdir(), "page-bridge-"));
  const state = {};
  let server = null;
  try {
    const started = start_scan_server(box, 0);
    server = started.server;
    state.server = server;
    const port = await started.port;
    failures += await run_checks(native_checks(bridge, port, box, state));
  } catch (error) {
    failures++;
    console.log("FAIL the scan server: " + (error && error.stack ? error.stack : error));
  } finally {
    if (state.events) state.events.close();
    if (server && server.exitCode === null) server.kill("SIGKILL");
  }
  if (failures === 0) rmSync(box, { recursive: true, force: true });
  const server_kind = IS_THE_WASM_SERVER_CHECKED
    ? "the wasm scan server"
    : IS_THE_WINDOWS_SERVER_CHECKED
      ? "ftwebd_simulated.exe under wine"
      : "ftwebd_simulated";
  console.log(failures === 0 ? "page bridge on " + server_kind + ": all checks passed" : "page bridge on " + server_kind + ": " + failures + " checks failed (server folder " + box + ")");
  process.exit(failures === 0 ? 0 : 1);
};

if (isMainThread) {
  main();
} else {
  run_thread_side().catch((error) => parentPort.postMessage({ k: "error", message: String(error && error.stack ? error.stack : error) }));
}
