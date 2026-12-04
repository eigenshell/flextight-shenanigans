// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
{
  const bridge = (globalThis.scan_server_bridge = globalThis.scan_server_bridge || {});
  const text_encoder = new TextEncoder();
  const WEB_SOCKET_GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
  const KEY_RANDOM_BYTES = 16;
  const MASK_BYTES = 4;
  const FIN_BIT = 0x80;
  const RESERVED_BITS = 0x70;
  const OPCODE_BITS = 0x0f;
  const MASK_BIT = 0x80;
  const LENGTH_BITS = 0x7f;
  const LENGTH_7_MAX = 125;
  const LENGTH_16_MARK = 126;
  const LENGTH_64_MARK = 127;
  const LENGTH_16_MAX = 0xffff;
  const CONTROL_PAYLOAD_MAX_BYTES = 125;
  const CLOSE_REASON_MAX_BYTES = 123;
  const CLOSE_HANDSHAKE_WAIT_MS = 5000;
  const OPCODE = { CONTINUATION: 0x0, TEXT: 0x1, BINARY: 0x2, CLOSE: 0x8, PING: 0x9, PONG: 0xa };
  const CLOSE_CODE = { NORMAL: 1000, PROTOCOL_ERROR: 1002, NO_STATUS: 1005, ABNORMAL: 1006, INVALID_DATA: 1007 };
  const CONNECTING = 0;
  const OPEN = 1;
  const CLOSING = 2;
  const CLOSED = 3;

  const base64_of = (bytes) => btoa(String.fromCharCode(...bytes));

  const rotate_left = (value, bits) => (value << bits) | (value >>> (32 - bits));

  const sha1_without_subtle_crypto = (message) => {
    const padded_length = Math.ceil((message.length + 9) / 64) * 64;
    const padded = new Uint8Array(padded_length);
    padded.set(message);
    padded[message.length] = 0x80;
    const view = new DataView(padded.buffer);
    view.setUint32(padded_length - 4, message.length * 8);
    view.setUint32(padded_length - 8, Math.floor((message.length * 8) / 0x100000000));
    const state = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0];
    const words = new Uint32Array(80);
    for (let block = 0; block < padded_length; block += 64) {
      for (let index = 0; index < 16; index++) words[index] = view.getUint32(block + index * 4);
      for (let index = 16; index < 80; index++) {
        words[index] = rotate_left(words[index - 3] ^ words[index - 8] ^ words[index - 14] ^ words[index - 16], 1);
      }
      let [a, b, c, d, e] = state;
      for (let index = 0; index < 80; index++) {
        let mixed;
        let constant;
        if (index < 20) {
          mixed = (b & c) | (~b & d);
          constant = 0x5a827999;
        } else if (index < 40) {
          mixed = b ^ c ^ d;
          constant = 0x6ed9eba1;
        } else if (index < 60) {
          mixed = (b & c) | (b & d) | (c & d);
          constant = 0x8f1bbcdc;
        } else {
          mixed = b ^ c ^ d;
          constant = 0xca62c1d6;
        }
        const next = (rotate_left(a, 5) + mixed + e + constant + words[index]) >>> 0;
        e = d;
        d = c;
        c = rotate_left(b, 30) >>> 0;
        b = a;
        a = next;
      }
      state[0] = (state[0] + a) >>> 0;
      state[1] = (state[1] + b) >>> 0;
      state[2] = (state[2] + c) >>> 0;
      state[3] = (state[3] + d) >>> 0;
      state[4] = (state[4] + e) >>> 0;
    }
    const digest = new Uint8Array(20);
    const digest_view = new DataView(digest.buffer);
    state.forEach((word, index) => digest_view.setUint32(index * 4, word));
    return digest;
  };

  const sha1 = async (message) => {
    if (globalThis.crypto && globalThis.crypto.subtle) return new Uint8Array(await globalThis.crypto.subtle.digest("SHA-1", message));
    return sha1_without_subtle_crypto(message);
  };

  const expected_accept_key = async (key) => base64_of(await sha1(text_encoder.encode(key + WEB_SOCKET_GUID)));

  const frame_of = (opcode, payload) => {
    const length_field_bytes = payload.length <= LENGTH_7_MAX ? 0 : payload.length <= LENGTH_16_MAX ? 2 : 8;
    const head_bytes = 2 + length_field_bytes + MASK_BYTES;
    const frame = new Uint8Array(head_bytes + payload.length);
    const view = new DataView(frame.buffer);
    frame[0] = FIN_BIT | opcode;
    if (length_field_bytes === 0) frame[1] = MASK_BIT | payload.length;
    if (length_field_bytes === 2) {
      frame[1] = MASK_BIT | LENGTH_16_MARK;
      view.setUint16(2, payload.length);
    }
    if (length_field_bytes === 8) {
      frame[1] = MASK_BIT | LENGTH_64_MARK;
      view.setBigUint64(2, BigInt(payload.length));
    }
    const mask = crypto.getRandomValues(new Uint8Array(MASK_BYTES));
    frame.set(mask, head_bytes - MASK_BYTES);
    for (let index = 0; index < payload.length; index++) frame[head_bytes + index] = payload[index] ^ mask[index % MASK_BYTES];
    return frame;
  };

  const close_payload_of = (code, reason_bytes) => {
    if (code === undefined) return new Uint8Array(0);
    const payload = new Uint8Array(2 + reason_bytes.length);
    new DataView(payload.buffer).setUint16(0, code);
    payload.set(reason_bytes, 2);
    return payload;
  };

  const create_close_event = (init) => {
    if (typeof CloseEvent === "function") return new CloseEvent("close", init);
    const event = new Event("close");
    for (const [name, value] of Object.entries(init)) Object.defineProperty(event, name, { value });
    return event;
  };

  const protocols_of = (protocols) => {
    const list = protocols === undefined ? [] : typeof protocols === "string" ? [protocols] : [...protocols].map(String);
    const token = /^[!#$%&'*+\-.^_`|~0-9A-Za-z]+$/;
    if (list.some((protocol) => !token.test(protocol)) || new Set(list).size !== list.length) {
      throw new DOMException("WebSocket: a bad subprotocol list", "SyntaxError");
    }
    return list;
  };

  class frame_reader {
    constructor() {
      this.head = new Uint8Array(0);
      this.payload = null;
      this.payload_filled_bytes = 0;
      this.frame = null;
    }

    take(chunk, on_frame) {
      let offset = 0;
      while (offset < chunk.length) {
        if (this.payload === null) {
          const head_bytes_wanted = this.head_bytes_wanted();
          const taken = chunk.subarray(offset, offset + head_bytes_wanted - this.head.length);
          this.head = bridge.join_bytes(this.head, taken.slice());
          offset += taken.length;
          if (this.head.length < this.head_bytes_wanted()) continue;
          this.frame = this.parse_head();
          this.head = new Uint8Array(0);
          this.payload = new Uint8Array(this.frame.length_bytes);
          this.payload_filled_bytes = 0;
        }
        const taken = chunk.subarray(offset, offset + this.payload.length - this.payload_filled_bytes);
        this.payload.set(taken, this.payload_filled_bytes);
        this.payload_filled_bytes += taken.length;
        offset += taken.length;
        if (this.payload_filled_bytes === this.payload.length) this.complete_frame(on_frame);
      }
      if (this.payload !== null && this.payload.length === 0) this.complete_frame(on_frame);
    }

    complete_frame(on_frame) {
      const frame = { ...this.frame, payload: this.payload };
      this.payload = null;
      this.frame = null;
      on_frame(frame);
    }

    head_bytes_wanted() {
      if (this.head.length < 2) return 2;
      const length_mark = this.head[1] & LENGTH_BITS;
      const length_field_bytes = length_mark === LENGTH_16_MARK ? 2 : length_mark === LENGTH_64_MARK ? 8 : 0;
      const mask_bytes = this.head[1] & MASK_BIT ? MASK_BYTES : 0;
      return 2 + length_field_bytes + mask_bytes;
    }

    parse_head() {
      const view = new DataView(this.head.buffer, this.head.byteOffset, this.head.length);
      const length_mark = this.head[1] & LENGTH_BITS;
      let length_bytes = length_mark;
      if (length_mark === LENGTH_16_MARK) length_bytes = view.getUint16(2);
      if (length_mark === LENGTH_64_MARK) {
        const length_big = view.getBigUint64(2);
        if (length_big > BigInt(Number.MAX_SAFE_INTEGER)) throw new RangeError("a frame longer than this page can hold");
        length_bytes = Number(length_big);
      }
      return {
        is_final: (this.head[0] & FIN_BIT) !== 0,
        reserved_bits: this.head[0] & RESERVED_BITS,
        opcode: this.head[0] & OPCODE_BITS,
        is_masked: (this.head[1] & MASK_BIT) !== 0,
        length_bytes,
      };
    }
  }

  const create_web_socket_class = (transport, location, original_web_socket) => {
    class bridged_web_socket extends EventTarget {
      #url;
      #ready_state = CONNECTING;
      #binary_type = "blob";
      #buffered_amount_bytes = 0;
      #protocol = "";
      #connection = null;
      #send_chain = Promise.resolve();
      #message_fragments = [];
      #message_opcode = null;
      #is_close_sent = false;
      #close_received = null;
      #is_failed = false;
      #close_wait_timer = null;
      #text_decoder = new TextDecoder("utf-8", { fatal: true });

      constructor(url, protocols) {
        super();
        let parsed_url;
        try {
          parsed_url = new URL(String(url), location.href);
        } catch (error) {
          throw new DOMException("WebSocket: a bad URL: " + url, "SyntaxError");
        }
        if (parsed_url.protocol === "http:") parsed_url.protocol = "ws:";
        if (parsed_url.protocol === "https:") parsed_url.protocol = "wss:";
        if ((parsed_url.protocol !== "ws:" && parsed_url.protocol !== "wss:") || parsed_url.hash !== "") {
          throw new DOMException("WebSocket: not a ws: or wss: URL: " + url, "SyntaxError");
        }
        this.#url = parsed_url.href;
        this.#connect(protocols_of(protocols));
      }

      get url() {
        return this.#url;
      }

      get readyState() {
        return this.#ready_state;
      }

      get bufferedAmount() {
        return this.#buffered_amount_bytes;
      }

      get extensions() {
        return "";
      }

      get protocol() {
        return this.#protocol;
      }

      get binaryType() {
        return this.#binary_type;
      }

      set binaryType(value) {
        if (value === "blob" || value === "arraybuffer") this.#binary_type = value;
      }

      send(data) {
        if (this.#ready_state === CONNECTING) throw new DOMException("WebSocket is still connecting", "InvalidStateError");
        const message = this.#message_of(data);
        this.#buffered_amount_bytes += message.length_bytes;
        if (this.#ready_state !== OPEN || this.#is_close_sent) return;
        this.#send_chain = this.#send_chain.then(async () => {
          const payload = await message.payload();
          if (this.#connection !== null && !this.#is_failed) this.#connection.write(frame_of(message.opcode, payload));
          this.#buffered_amount_bytes -= message.length_bytes;
        });
      }

      close(code, reason) {
        if (code !== undefined && code !== 1000 && !(code >= 3000 && code <= 4999)) {
          throw new DOMException("WebSocket close code must be 1000 or 3000 to 4999", "InvalidAccessError");
        }
        const reason_bytes = text_encoder.encode(reason === undefined ? "" : String(reason));
        if (reason_bytes.length > CLOSE_REASON_MAX_BYTES) throw new DOMException("WebSocket close reason is over 123 bytes", "SyntaxError");
        if (this.#ready_state === CLOSING || this.#ready_state === CLOSED) return;
        if (this.#ready_state === CONNECTING) {
          this.#is_failed = true;
          this.#ready_state = CLOSING;
          if (this.#connection !== null) this.#connection.close();
          setTimeout(() => this.#connection_closed(), 0);
          return;
        }
        this.#ready_state = CLOSING;
        this.#send_close_frame(code, reason_bytes);
      }

      #message_of(data) {
        if (typeof data === "string") {
          const bytes = text_encoder.encode(data);
          return { opcode: OPCODE.TEXT, length_bytes: bytes.length, payload: async () => bytes };
        }
        if (typeof Blob === "function" && data instanceof Blob) {
          return { opcode: OPCODE.BINARY, length_bytes: data.size, payload: async () => new Uint8Array(await data.arrayBuffer()) };
        }
        if (data instanceof ArrayBuffer || ArrayBuffer.isView(data)) {
          const bytes = bridge.bytes_of(data).slice();
          return { opcode: OPCODE.BINARY, length_bytes: bytes.length, payload: async () => bytes };
        }
        const bytes = text_encoder.encode(String(data));
        return { opcode: OPCODE.TEXT, length_bytes: bytes.length, payload: async () => bytes };
      }

      #send_close_frame(code, reason_bytes) {
        if (this.#is_close_sent) return;
        this.#is_close_sent = true;
        const payload = close_payload_of(code, reason_bytes);
        this.#send_chain = this.#send_chain.then(() => {
          if (this.#connection !== null && !this.#is_failed) this.#connection.write(frame_of(OPCODE.CLOSE, payload));
          this.#close_wait_timer = setTimeout(() => this.#connection_closed(), CLOSE_HANDSHAKE_WAIT_MS);
        });
      }

      #fail_the_connection(close_code, close_reason) {
        if (this.#is_failed || this.#ready_state === CLOSED) return;
        this.#is_failed = true;
        if (close_code !== undefined && this.#connection !== null && !this.#is_close_sent) {
          this.#is_close_sent = true;
          this.#connection.write(frame_of(OPCODE.CLOSE, close_payload_of(close_code, text_encoder.encode(close_reason || ""))));
        }
        if (this.#connection !== null) this.#connection.close();
        this.#connection_closed();
      }

      #connection_closed() {
        if (this.#ready_state === CLOSED) return;
        if (this.#close_wait_timer !== null) clearTimeout(this.#close_wait_timer);
        this.#close_wait_timer = null;
        if (this.#connection !== null) this.#connection.close();
        const is_clean = this.#close_received !== null && this.#is_close_sent && !this.#is_failed;
        this.#ready_state = CLOSED;
        if (this.#is_failed) this.dispatchEvent(new Event("error"));
        this.dispatchEvent(
          create_close_event({
            wasClean: is_clean,
            code: is_clean ? this.#close_received.code : CLOSE_CODE.ABNORMAL,
            reason: is_clean ? this.#close_received.reason : "",
          })
        );
      }

      async #connect(protocols) {
        const http_url = new URL(this.#url);
        http_url.protocol = http_url.protocol === "wss:" ? "https:" : "http:";
        const key = base64_of(crypto.getRandomValues(new Uint8Array(KEY_RANDOM_BYTES)));
        const header_pairs = [
          ["Upgrade", "websocket"],
          ["Connection", "Upgrade"],
          ["Sec-WebSocket-Key", key],
          ["Sec-WebSocket-Version", "13"],
          ["Origin", new URL(location.href).origin],
        ];
        if (protocols.length > 0) header_pairs.push(["Sec-WebSocket-Protocol", protocols.join(", ")]);
        let exchange;
        try {
          exchange = await bridge.exchange_head(transport, "GET", http_url, header_pairs, null, null);
        } catch (error) {
          this.#fail_the_connection();
          return;
        }
        this.#connection = exchange.connection;
        if (this.#is_failed) {
          this.#connection.close();
          return;
        }
        const chosen_protocol = exchange.headers.get("sec-websocket-protocol");
        const is_accepted =
          exchange.status === 101 &&
          (exchange.headers.get("upgrade") || "").trim().toLowerCase() === "websocket" &&
          bridge.has_list_item_ignoring_case(exchange.headers.get("connection"), "upgrade") &&
          exchange.headers.get("sec-websocket-accept") === (await expected_accept_key(key)) &&
          exchange.headers.get("sec-websocket-extensions") === null &&
          (chosen_protocol === null || protocols.includes(chosen_protocol));
        if (!is_accepted || this.#is_failed) {
          this.#fail_the_connection();
          return;
        }
        this.#protocol = chosen_protocol || "";
        this.#ready_state = OPEN;
        this.dispatchEvent(new Event("open"));
        await this.#read_frames(exchange.connection.reader);
      }

      async #read_frames(reader) {
        const frames = new frame_reader();
        for (;;) {
          let chunk;
          try {
            chunk = await reader.read_chunk();
          } catch (error) {
            chunk = null;
          }
          if (chunk === null || this.#ready_state === CLOSED) break;
          try {
            frames.take(chunk, (frame) => this.#take_frame(frame));
          } catch (error) {
            this.#fail_the_connection(CLOSE_CODE.PROTOCOL_ERROR, "a frame this page cannot take");
          }
          if (this.#ready_state === CLOSED) return;
        }
        this.#connection_closed();
      }

      #take_frame(frame) {
        if (this.#is_failed || this.#ready_state === CLOSED) return;
        const is_control = frame.opcode >= OPCODE.CLOSE;
        const is_known = Object.values(OPCODE).includes(frame.opcode);
        if (
          !is_known ||
          frame.reserved_bits !== 0 ||
          frame.is_masked ||
          (is_control && (!frame.is_final || frame.payload.length > CONTROL_PAYLOAD_MAX_BYTES))
        ) {
          this.#fail_the_connection(CLOSE_CODE.PROTOCOL_ERROR, "a frame a server may not send");
          return;
        }
        switch (frame.opcode) {
          case OPCODE.PING:
            if (!this.#is_close_sent) this.#send_chain = this.#send_chain.then(() => this.#connection.write(frame_of(OPCODE.PONG, frame.payload)));
            return;
          case OPCODE.PONG:
            return;
          case OPCODE.CLOSE:
            this.#take_close_frame(frame.payload);
            return;
          case OPCODE.CONTINUATION:
            if (this.#message_opcode === null) {
              this.#fail_the_connection(CLOSE_CODE.PROTOCOL_ERROR, "a continuation without a message");
              return;
            }
            break;
          default:
            if (this.#message_opcode !== null) {
              this.#fail_the_connection(CLOSE_CODE.PROTOCOL_ERROR, "a new message inside a fragmented one");
              return;
            }
            this.#message_opcode = frame.opcode;
            break;
        }
        this.#message_fragments.push(frame.payload);
        if (frame.is_final) this.#take_message();
      }

      #take_message() {
        const opcode = this.#message_opcode;
        const fragments = this.#message_fragments;
        this.#message_opcode = null;
        this.#message_fragments = [];
        const payload = fragments.length === 1 ? fragments[0] : fragments.reduce(bridge.join_bytes, new Uint8Array(0));
        if (this.#ready_state !== OPEN || this.#close_received !== null) return;
        let data;
        if (opcode === OPCODE.TEXT) {
          try {
            data = this.#text_decoder.decode(payload);
          } catch (error) {
            this.#fail_the_connection(CLOSE_CODE.INVALID_DATA, "a text message that is not UTF-8");
            return;
          }
        } else {
          const buffer = payload.byteOffset === 0 && payload.byteLength === payload.buffer.byteLength ? payload.buffer : payload.slice().buffer;
          data = this.#binary_type === "arraybuffer" ? buffer : new Blob([buffer]);
        }
        this.dispatchEvent(bridge.create_message_event("message", { data, origin: new URL(this.#url).origin }));
      }

      #take_close_frame(payload) {
        if (payload.length === 1) {
          this.#fail_the_connection(CLOSE_CODE.PROTOCOL_ERROR, "a close frame of one byte");
          return;
        }
        let reason = "";
        try {
          reason = payload.length > 2 ? this.#text_decoder.decode(payload.subarray(2)) : "";
        } catch (error) {
          this.#fail_the_connection(CLOSE_CODE.INVALID_DATA, "a close reason that is not UTF-8");
          return;
        }
        const code = payload.length >= 2 ? new DataView(payload.buffer, payload.byteOffset).getUint16(0) : CLOSE_CODE.NO_STATUS;
        this.#close_received = { code, reason };
        if (this.#ready_state === OPEN) this.#ready_state = CLOSING;
        this.#send_close_frame(code === CLOSE_CODE.NO_STATUS ? undefined : code, new Uint8Array(0));
      }
    }

    bridge.define_constants(bridged_web_socket, { CONNECTING, OPEN, CLOSING, CLOSED });
    bridge.define_event_handler_attributes(bridged_web_socket, ["open", "message", "error", "close"]);
    Object.defineProperty(bridged_web_socket, "name", { value: "WebSocket" });

    const web_socket_choosing_its_way = function WebSocket(url, protocols) {
      if (!new.target) throw new TypeError("WebSocket needs new");
      let http_url = null;
      try {
        http_url = bridge.scan_server_http_url_or_null(url, location);
      } catch (error) {
        http_url = null;
      }
      if (http_url === null && original_web_socket) {
        return protocols === undefined ? new original_web_socket(url) : new original_web_socket(url, protocols);
      }
      return new bridged_web_socket(url, protocols);
    };
    web_socket_choosing_its_way.prototype = bridged_web_socket.prototype;
    bridge.define_constants(web_socket_choosing_its_way, { CONNECTING, OPEN, CLOSING, CLOSED });
    return web_socket_choosing_its_way;
  };

  Object.assign(bridge, { create_web_socket_class, sha1_without_subtle_crypto, frame_of });
}
