// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
{
  const bridge = (globalThis.scan_server_bridge = globalThis.scan_server_bridge || {});
  const text_encoder = new TextEncoder();
  const head_decoder = new TextDecoder("latin1");
  const HEAD_END = Uint8Array.of(13, 10, 13, 10);
  const LINE_END = Uint8Array.of(13, 10);
  const RESPONSE_HEAD_MAX_BYTES = 65536;
  const CHUNK_SIZE_LINE_MAX_BYTES = 1024;
  const REDIRECTS_FOLLOWED_MAX = 20;
  const SCAN_SERVER_PATH_ROOTS = ["/api", "/setup"];
  const STATUSES_WITHOUT_BODY = [101, 103, 204, 205, 304];
  const REDIRECT_STATUSES = [301, 302, 303, 307, 308];
  const HEADERS_THE_BRIDGE_WRITES = ["host", "connection", "content-length", "transfer-encoding", "keep-alive", "upgrade"];
  const DECOMPRESSION_FORMAT_BY_CONTENT_ENCODING = { gzip: "gzip", "x-gzip": "gzip", deflate: "deflate" };

  const join_bytes = (first, second) => {
    if (first.length === 0) return second;
    const joined = new Uint8Array(first.length + second.length);
    joined.set(first, 0);
    joined.set(second, first.length);
    return joined;
  };

  const find_bytes = (haystack, needle, search_from) => {
    for (let start = Math.max(0, search_from); start + needle.length <= haystack.length; start++) {
      let matched = 0;
      while (matched < needle.length && haystack[start + matched] === needle[matched]) matched++;
      if (matched === needle.length) return start;
    }
    return -1;
  };

  const bytes_of = (data) => {
    if (data instanceof Uint8Array) return data;
    if (ArrayBuffer.isView(data)) return new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
    return new Uint8Array(data);
  };

  class byte_reader {
    constructor() {
      this.chunks = [];
      this.is_ended = false;
      this.failure = null;
      this.wake_waiting_reader = null;
    }

    push(bytes) {
      if (bytes.length > 0) this.chunks.push(bytes);
      this.wake();
    }

    finish() {
      this.is_ended = true;
      this.wake();
    }

    fail(error) {
      if (this.failure === null) this.failure = error;
      this.wake();
    }

    wake() {
      const wake_waiting_reader = this.wake_waiting_reader;
      this.wake_waiting_reader = null;
      if (wake_waiting_reader) wake_waiting_reader();
    }

    unread(bytes) {
      if (bytes.length > 0) this.chunks.unshift(bytes);
    }

    async read_chunk() {
      for (;;) {
        if (this.failure !== null) throw this.failure;
        if (this.chunks.length > 0) return this.chunks.shift();
        if (this.is_ended) return null;
        await new Promise((resolve) => (this.wake_waiting_reader = resolve));
      }
    }

    async read_through(delimiter, limit_bytes, what) {
      let collected = new Uint8Array(0);
      for (;;) {
        const found = find_bytes(collected, delimiter, 0);
        if (found >= 0) {
          const end = found + delimiter.length;
          this.unread(collected.subarray(end));
          return collected.subarray(0, end);
        }
        if (collected.length > limit_bytes) throw new TypeError(what + " is longer than " + limit_bytes + " bytes");
        const chunk = await this.read_chunk();
        if (chunk === null) {
          if (collected.length === 0) return null;
          throw new TypeError("the connection closed in the middle of " + what);
        }
        collected = join_bytes(collected, chunk);
      }
    }

    async read_exactly(length_bytes, what) {
      let collected = new Uint8Array(0);
      while (collected.length < length_bytes) {
        const chunk = await this.read_chunk();
        if (chunk === null) throw new TypeError("the connection closed in the middle of " + what);
        collected = join_bytes(collected, chunk);
      }
      this.unread(collected.subarray(length_bytes));
      return collected.subarray(0, length_bytes);
    }
  }

  const open_connection = (transport) => {
    const reader = new byte_reader();
    const connection = transport.open({
      on_data: (bytes) => reader.push(bytes_of(bytes)),
      on_close: () => reader.finish(),
    });
    let is_closed = false;
    return {
      reader,
      write: (bytes) => {
        if (!is_closed) connection.write(bytes);
      },
      close: () => {
        if (is_closed) return;
        is_closed = true;
        connection.close();
        reader.finish();
      },
    };
  };

  const scan_server_http_url_or_null = (url_text, location) => {
    let url;
    try {
      url = new URL(String(url_text), location.href);
    } catch (error) {
      return null;
    }
    const scheme_by_web_socket_scheme = { "ws:": "http:", "wss:": "https:" };
    const http_url = new URL(url.href);
    if (scheme_by_web_socket_scheme[url.protocol]) http_url.protocol = scheme_by_web_socket_scheme[url.protocol];
    if (http_url.origin !== new URL(location.href).origin) return null;
    const is_scan_server_path = SCAN_SERVER_PATH_ROOTS.some(
      (root) => http_url.pathname === root || http_url.pathname.startsWith(root + "/")
    );
    return is_scan_server_path ? http_url : null;
  };

  const parse_response_head = (head_bytes) => {
    const lines = head_decoder.decode(head_bytes).split("\r\n");
    const status_line = lines[0].match(/^HTTP\/1\.[01] (\d{3})(?: (.*))?$/);
    if (!status_line) throw new TypeError("not an HTTP/1.1 status line: " + lines[0]);
    const headers = new Headers();
    for (const line of lines.slice(1)) {
      const colon_at = line.indexOf(":");
      if (colon_at <= 0) continue;
      try {
        headers.append(line.slice(0, colon_at).trim(), line.slice(colon_at + 1).trim());
      } catch (error) {
        continue;
      }
    }
    return { status: Number(status_line[1]), status_text: status_line[2] || "", headers };
  };

  const has_list_item_ignoring_case = (list, wanted) =>
    String(list || "")
      .split(",")
      .some((item) => item.trim().toLowerCase() === wanted);

  const serialize_request_head = (method, url, header_pairs) => {
    let head = method + " " + url.pathname + url.search + " HTTP/1.1\r\nHost: " + url.host + "\r\n";
    for (const [name, value] of header_pairs) head += name + ": " + value + "\r\n";
    return text_encoder.encode(head + "\r\n");
  };

  const exchange_head = async (transport, method, url, header_pairs, body_bytes, signal) => {
    const connection = open_connection(transport);
    const stop_on_abort = () => {
      connection.reader.fail(signal.reason);
      connection.close();
    };
    if (signal) signal.addEventListener("abort", stop_on_abort);
    const stop_listening_for_abort = () => {
      if (signal) signal.removeEventListener("abort", stop_on_abort);
    };
    try {
      connection.write(serialize_request_head(method, url, header_pairs));
      if (body_bytes && body_bytes.length > 0) connection.write(body_bytes);
      const head_bytes = await connection.reader.read_through(HEAD_END, RESPONSE_HEAD_MAX_BYTES, "the response head");
      if (head_bytes === null) throw new TypeError("the scan server closed the connection without an answer");
      return { connection, stop_listening_for_abort, ...parse_response_head(head_bytes) };
    } catch (error) {
      stop_listening_for_abort();
      connection.close();
      throw error;
    }
  };

  const read_fixed_length_body = (reader, length_bytes) => {
    let left_bytes = length_bytes;
    return async () => {
      if (left_bytes === 0) return null;
      const chunk = await reader.read_chunk();
      if (chunk === null) throw new TypeError("the connection closed " + left_bytes + " bytes before the end of the body");
      const taken = chunk.subarray(0, Math.min(chunk.length, left_bytes));
      left_bytes -= taken.length;
      return taken;
    };
  };

  const read_chunked_body = (reader) => {
    let left_in_chunk_bytes = 0;
    let is_done = false;
    return async () => {
      if (is_done) return null;
      if (left_in_chunk_bytes === 0) {
        const size_line = await reader.read_through(LINE_END, CHUNK_SIZE_LINE_MAX_BYTES, "a chunk size line");
        if (size_line === null) throw new TypeError("the connection closed before the last chunk");
        const size_text = head_decoder.decode(size_line).split(";")[0].trim();
        if (!/^[0-9a-fA-F]+$/.test(size_text)) throw new TypeError("a bad chunk size: " + size_text);
        left_in_chunk_bytes = parseInt(size_text, 16);
        if (left_in_chunk_bytes === 0) {
          for (;;) {
            const trailer_line = await reader.read_through(LINE_END, CHUNK_SIZE_LINE_MAX_BYTES, "the chunk trailer");
            if (trailer_line === null || trailer_line.length === LINE_END.length) break;
          }
          is_done = true;
          return null;
        }
      }
      const chunk = await reader.read_chunk();
      if (chunk === null) throw new TypeError("the connection closed in the middle of a chunk");
      const taken = chunk.subarray(0, Math.min(chunk.length, left_in_chunk_bytes));
      reader.unread(chunk.subarray(taken.length));
      left_in_chunk_bytes -= taken.length;
      if (left_in_chunk_bytes === 0) {
        const chunk_end = await reader.read_exactly(LINE_END.length, "a chunk end");
        if (chunk_end[0] !== 13 || chunk_end[1] !== 10) throw new TypeError("a chunk does not end with CRLF");
      }
      return taken;
    };
  };

  const read_body_until_close = (reader) => () => reader.read_chunk();

  const choose_body_reader = (exchange) => {
    const reader = exchange.connection.reader;
    if (has_list_item_ignoring_case(exchange.headers.get("transfer-encoding"), "chunked")) return read_chunked_body(reader);
    const content_length = exchange.headers.get("content-length");
    if (content_length !== null) {
      if (!/^\d+$/.test(content_length.trim())) throw new TypeError("a bad Content-Length: " + content_length);
      return read_fixed_length_body(reader, Number(content_length.trim()));
    }
    return read_body_until_close(reader);
  };

  const body_stream_of = (exchange) => {
    const read_next_piece = choose_body_reader(exchange);
    const finish = () => {
      exchange.stop_listening_for_abort();
      exchange.connection.close();
    };
    const stream = new ReadableStream({
      async pull(controller) {
        try {
          for (;;) {
            const piece = await read_next_piece();
            if (piece === null) {
              finish();
              controller.close();
              return;
            }
            if (piece.length > 0) {
              controller.enqueue(piece.slice());
              return;
            }
          }
        } catch (error) {
          finish();
          controller.error(error);
        }
      },
      cancel() {
        finish();
      },
    });
    const format = DECOMPRESSION_FORMAT_BY_CONTENT_ENCODING[(exchange.headers.get("content-encoding") || "").trim().toLowerCase()];
    if (format && typeof DecompressionStream === "function") return stream.pipeThrough(new DecompressionStream(format));
    return stream;
  };

  const response_of = (exchange, method, url, is_redirected) => {
    if (exchange.status < 200 || exchange.status > 599) {
      exchange.stop_listening_for_abort();
      exchange.connection.close();
      throw new TypeError("the scan server answered " + exchange.status + " to a fetch");
    }
    const has_body = method !== "HEAD" && !STATUSES_WITHOUT_BODY.includes(exchange.status);
    if (!has_body) {
      exchange.stop_listening_for_abort();
      exchange.connection.close();
    }
    const response = new Response(has_body ? body_stream_of(exchange) : null, {
      status: exchange.status,
      statusText: exchange.status_text,
      headers: exchange.headers,
    });
    Object.defineProperty(response, "url", { value: url.href });
    Object.defineProperty(response, "redirected", { value: is_redirected });
    return response;
  };

  const request_header_pairs = (request, body_bytes) => {
    const pairs = [];
    for (const [name, value] of request.headers) {
      if (!HEADERS_THE_BRIDGE_WRITES.includes(name)) pairs.push([name, value]);
    }
    if (!request.headers.has("accept")) pairs.push(["Accept", "*/*"]);
    if (body_bytes !== null) pairs.push(["Content-Length", String(body_bytes.length)]);
    else if (request.method !== "GET" && request.method !== "HEAD") pairs.push(["Content-Length", "0"]);
    pairs.push(["Connection", "close"]);
    return pairs;
  };

  const method_after_redirect = (status, method) => {
    if (status === 303 && method !== "HEAD") return "GET";
    if ((status === 301 || status === 302) && method === "POST") return "GET";
    return method;
  };

  const as_network_error = (error, signal) => {
    if (signal && signal.aborted) return signal.reason;
    const network_error = new TypeError("Failed to fetch from the scan server: " + (error && error.message ? error.message : error));
    network_error.cause = error;
    return network_error;
  };

  const fetch_from_scan_server = async (transport, location, fall_back_fetch, input, init) => {
    const request = input instanceof Request && init === undefined ? input : new Request(input instanceof Request ? input : new URL(String(input), location.href).href, init);
    const signal = request.signal;
    if (signal && signal.aborted) throw signal.reason;
    let method = request.method;
    let body_bytes = request.body ? new Uint8Array(await request.arrayBuffer()) : null;
    let url = new URL(request.url);
    let header_pairs = request_header_pairs(request, body_bytes);
    for (let redirects = 0; ; redirects++) {
      let exchange;
      try {
        exchange = await exchange_head(transport, method, url, header_pairs, body_bytes, signal);
      } catch (error) {
        throw as_network_error(error, signal);
      }
      const location_header = exchange.headers.get("location");
      const is_followed_redirect = REDIRECT_STATUSES.includes(exchange.status) && location_header !== null && request.redirect !== "manual";
      if (!is_followed_redirect) return response_of(exchange, method, url, redirects > 0);
      exchange.stop_listening_for_abort();
      exchange.connection.close();
      if (request.redirect === "error") throw new TypeError("the scan server redirected a fetch made with redirect: error");
      if (redirects + 1 > REDIRECTS_FOLLOWED_MAX) throw new TypeError("too many redirects from the scan server");
      const next_url = new URL(location_header, url);
      const next_method = method_after_redirect(exchange.status, method);
      if (next_method !== method) {
        body_bytes = null;
        header_pairs = header_pairs.filter(([name]) => !["content-type", "content-length"].includes(name.toLowerCase()));
        if (next_method !== "GET" && next_method !== "HEAD") header_pairs.splice(-1, 0, ["Content-Length", "0"]);
      }
      method = next_method;
      if (scan_server_http_url_or_null(next_url.href, location) === null) {
        return fall_back_fetch(next_url.href, { method, headers: request.headers, body: body_bytes, signal, redirect: request.redirect });
      }
      url = next_url;
    }
  };

  const create_bridged_fetch = (transport, location, original_fetch) => {
    const bridged_fetch = (input, init) => {
      const url_text = input instanceof Request ? input.url : input;
      if (scan_server_http_url_or_null(url_text, location) === null) return original_fetch(input, init);
      return fetch_from_scan_server(transport, location, original_fetch, input, init);
    };
    return bridged_fetch;
  };

  const define_event_handler_attributes = (target_class, event_types) => {
    for (const event_type of event_types) {
      const handlers = new WeakMap();
      Object.defineProperty(target_class.prototype, "on" + event_type, {
        configurable: true,
        enumerable: true,
        get() {
          const slot = handlers.get(this);
          return slot ? slot.handler : null;
        },
        set(handler) {
          let slot = handlers.get(this);
          if (!slot) {
            slot = { handler: null };
            handlers.set(this, slot);
            this.addEventListener(event_type, (event) => {
              if (typeof slot.handler === "function") slot.handler.call(this, event);
            });
          }
          slot.handler = typeof handler === "function" ? handler : null;
        },
      });
    }
  };

  const define_constants = (target_class, constants) => {
    for (const [name, value] of Object.entries(constants)) {
      const property = { value, enumerable: true };
      Object.defineProperty(target_class, name, property);
      Object.defineProperty(target_class.prototype, name, property);
    }
  };

  const create_message_event = (event_type, init) => {
    if (typeof MessageEvent === "function") return new MessageEvent(event_type, init);
    const event = new Event(event_type);
    for (const [name, value] of Object.entries(init)) Object.defineProperty(event, name, { value });
    return event;
  };

  Object.assign(bridge, {
    byte_reader,
    bytes_of,
    join_bytes,
    open_connection,
    parse_response_head,
    has_list_item_ignoring_case,
    serialize_request_head,
    scan_server_http_url_or_null,
    exchange_head,
    fetch_from_scan_server,
    create_bridged_fetch,
    define_event_handler_attributes,
    define_constants,
    create_message_event,
    HEAD_END,
    RESPONSE_HEAD_MAX_BYTES,
  });
}
