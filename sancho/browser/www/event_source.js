// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
{
  const bridge = (globalThis.scan_server_bridge = globalThis.scan_server_bridge || {});
  const DEFAULT_RECONNECTION_TIME_MS = 3000;
  const CONNECTING = 0;
  const OPEN = 1;
  const CLOSED = 2;

  const is_event_stream = (content_type) => (content_type || "").split(";")[0].trim().toLowerCase() === "text/event-stream";

  const create_event_source_class = (transport, location, original_fetch, original_event_source) => {
    const fetch_stream = (url, init) => bridge.fetch_from_scan_server(transport, location, original_fetch, url, init);

    class bridged_event_source extends EventTarget {
      #url;
      #with_credentials;
      #ready_state = CONNECTING;
      #last_event_id = "";
      #reconnection_time_ms = DEFAULT_RECONNECTION_TIME_MS;
      #abort_controller = null;
      #reconnect_timer = null;

      constructor(url, options) {
        super();
        if (arguments.length === 0) throw new TypeError("EventSource needs a URL");
        try {
          this.#url = new URL(String(url), location.href).href;
        } catch (error) {
          throw new DOMException("EventSource: a bad URL: " + url, "SyntaxError");
        }
        this.#with_credentials = Boolean(options && options.withCredentials);
        this.#connect();
      }

      get url() {
        return this.#url;
      }

      get withCredentials() {
        return this.#with_credentials;
      }

      get readyState() {
        return this.#ready_state;
      }

      close() {
        this.#ready_state = CLOSED;
        if (this.#reconnect_timer !== null) clearTimeout(this.#reconnect_timer);
        this.#reconnect_timer = null;
        if (this.#abort_controller) this.#abort_controller.abort();
        this.#abort_controller = null;
      }

      #fire(event_type) {
        this.dispatchEvent(new Event(event_type));
      }

      #fail_the_connection() {
        if (this.#ready_state === CLOSED) return;
        this.#ready_state = CLOSED;
        this.#abort_controller = null;
        this.#fire("error");
      }

      #reestablish_the_connection() {
        if (this.#ready_state === CLOSED) return;
        this.#abort_controller = null;
        this.#ready_state = CONNECTING;
        this.#fire("error");
        if (this.#ready_state !== CONNECTING || this.#reconnect_timer !== null) return;
        this.#reconnect_timer = setTimeout(() => {
          this.#reconnect_timer = null;
          if (this.#ready_state === CONNECTING) this.#connect();
        }, this.#reconnection_time_ms);
      }

      async #connect() {
        const abort_controller = new AbortController();
        this.#abort_controller = abort_controller;
        const headers = { Accept: "text/event-stream", "Cache-Control": "no-cache" };
        if (this.#last_event_id !== "") headers["Last-Event-ID"] = this.#last_event_id;
        let response;
        try {
          response = await fetch_stream(this.#url, { headers, cache: "no-store", signal: abort_controller.signal });
        } catch (error) {
          if (abort_controller.signal.aborted || this.#abort_controller !== abort_controller) return;
          this.#reestablish_the_connection();
          return;
        }
        if (this.#abort_controller !== abort_controller) {
          abort_controller.abort();
          return;
        }
        if (response.status !== 200 || !is_event_stream(response.headers.get("content-type"))) {
          abort_controller.abort();
          this.#fail_the_connection();
          return;
        }
        this.#ready_state = OPEN;
        this.#fire("open");
        await this.#read_events(response.body, abort_controller);
        if (this.#abort_controller === abort_controller) this.#reestablish_the_connection();
      }

      async #read_events(body, abort_controller) {
        const decoder = new TextDecoder("utf-8");
        const parser = {
          pending_line: "",
          is_after_carriage_return: false,
          event_type: "",
          data: "",
          last_event_id: this.#last_event_id,
        };
        const reader = body.getReader();
        try {
          for (;;) {
            const { value, done } = await reader.read();
            if (done) break;
            this.#take_text(parser, decoder.decode(value, { stream: true }), abort_controller);
            if (this.#abort_controller !== abort_controller) break;
          }
        } catch (error) {
          return;
        } finally {
          reader.releaseLock();
        }
      }

      #take_text(parser, text, abort_controller) {
        let line_start = 0;
        for (let at = 0; at < text.length; at++) {
          const character = text[at];
          if (character === "\n" && parser.is_after_carriage_return && at === line_start) {
            parser.is_after_carriage_return = false;
            line_start = at + 1;
            continue;
          }
          parser.is_after_carriage_return = false;
          if (character !== "\r" && character !== "\n") continue;
          const line = parser.pending_line + text.slice(line_start, at);
          parser.pending_line = "";
          parser.is_after_carriage_return = character === "\r";
          line_start = at + 1;
          this.#take_line(parser, line);
          if (this.#abort_controller !== abort_controller) return;
        }
        parser.pending_line += text.slice(line_start);
      }

      #take_line(parser, line) {
        if (line === "") {
          this.#dispatch(parser);
          return;
        }
        if (line.startsWith(":")) return;
        const colon_at = line.indexOf(":");
        const field = colon_at < 0 ? line : line.slice(0, colon_at);
        let value = colon_at < 0 ? "" : line.slice(colon_at + 1);
        if (value.startsWith(" ")) value = value.slice(1);
        switch (field) {
          case "event":
            parser.event_type = value;
            break;
          case "data":
            parser.data += value + "\n";
            break;
          case "id":
            if (!value.includes("\u0000")) parser.last_event_id = value;
            break;
          case "retry":
            if (/^[0-9]+$/.test(value)) this.#reconnection_time_ms = Number(value);
            break;
          default:
            break;
        }
      }

      #dispatch(parser) {
        this.#last_event_id = parser.last_event_id;
        const data = parser.data;
        const event_type = parser.event_type || "message";
        parser.data = "";
        parser.event_type = "";
        if (data === "") return;
        if (this.#ready_state === CLOSED) return;
        this.dispatchEvent(
          bridge.create_message_event(event_type, {
            data: data.endsWith("\n") ? data.slice(0, -1) : data,
            origin: new URL(this.#url).origin,
            lastEventId: this.#last_event_id,
          })
        );
      }
    }

    bridge.define_constants(bridged_event_source, { CONNECTING, OPEN, CLOSED });
    bridge.define_event_handler_attributes(bridged_event_source, ["open", "message", "error"]);
    Object.defineProperty(bridged_event_source, "name", { value: "EventSource" });

    const event_source_choosing_its_way = function EventSource(url, options) {
      if (!new.target) throw new TypeError("EventSource needs new");
      if (original_event_source && bridge.scan_server_http_url_or_null(url, location) === null) {
        return new original_event_source(url, options);
      }
      return new bridged_event_source(url, options);
    };
    event_source_choosing_its_way.prototype = bridged_event_source.prototype;
    bridge.define_constants(event_source_choosing_its_way, { CONNECTING, OPEN, CLOSED });
    return event_source_choosing_its_way;
  };

  bridge.create_event_source_class = create_event_source_class;
}
