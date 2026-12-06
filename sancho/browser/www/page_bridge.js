// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
{
  const bridge = (globalThis.scan_server_bridge = globalThis.scan_server_bridge || {});
  const WORKER_BOOTSTRAP_NAME = "bridge_worker.js";
  const PORT_MESSAGE_KEY = "scan_server_bridge_port";
  const loaded_from_url =
    typeof document !== "undefined" && document.currentScript && document.currentScript.src ? document.currentScript.src : null;

  const create_message_port_transport = (port_or_null) => {
    let port = null;
    let next_connection_id = 1;
    const posts_waiting_for_the_port = [];
    const callbacks_by_connection_id = new Map();
    const post = (message, transfer) => {
      if (port === null) posts_waiting_for_the_port.push([message, transfer]);
      else port.postMessage(message, transfer);
    };
    const take_message = (event) => {
      const message = event.data;
      if (message === null || typeof message !== "object") return;
      if ("data" in message && callbacks_by_connection_id.has(message.data)) {
        callbacks_by_connection_id.get(message.data).on_data(bridge.bytes_of(message.bytes));
      } else if ("close" in message && callbacks_by_connection_id.has(message.close)) {
        const callbacks = callbacks_by_connection_id.get(message.close);
        callbacks_by_connection_id.delete(message.close);
        callbacks.on_close();
      }
    };
    const attach = (new_port) => {
      port = new_port;
      port.addEventListener("message", take_message);
      if (typeof port.start === "function") port.start();
      for (const [message, transfer] of posts_waiting_for_the_port.splice(0)) port.postMessage(message, transfer);
    };
    if (port_or_null !== null && port_or_null !== undefined) attach(port_or_null);
    return {
      attach,
      is_attached: () => port !== null,
      open(callbacks) {
        const connection_id = next_connection_id++;
        callbacks_by_connection_id.set(connection_id, callbacks);
        post({ open: connection_id }, []);
        return {
          write(bytes) {
            if (!callbacks_by_connection_id.has(connection_id)) return;
            const copy = bridge.bytes_of(bytes).slice();
            post({ data: connection_id, bytes: copy }, [copy.buffer]);
          },
          close() {
            if (callbacks_by_connection_id.delete(connection_id)) post({ close: connection_id }, []);
          },
        };
      },
    };
  };

  const create_lazy_worker_transport = (start_worker) => {
    const transport = create_message_port_transport(null);
    let worker = null;
    const server_worker = () => {
      if (worker === null) {
        worker = start_worker();
        transport.attach(worker);
      }
      return worker;
    };
    return {
      open(callbacks) {
        server_worker();
        return transport.open(callbacks);
      },
      server_worker,
    };
  };

  const relay_port_to_transport = (port, transport) => {
    const connections = new Map();
    port.addEventListener("message", (event) => {
      const message = event.data;
      if (message === null || typeof message !== "object") return;
      if ("open" in message && !connections.has(message.open)) {
        const connection_id = message.open;
        connections.set(
          connection_id,
          transport.open({
            on_data: (bytes) => {
              const copy = bridge.bytes_of(bytes).slice();
              port.postMessage({ data: connection_id, bytes: copy }, [copy.buffer]);
            },
            on_close: () => {
              if (connections.delete(connection_id)) port.postMessage({ close: connection_id });
            },
          })
        );
      } else if ("data" in message && connections.has(message.data)) {
        connections.get(message.data).write(bridge.bytes_of(message.bytes));
      } else if ("close" in message && connections.has(message.close)) {
        const connection = connections.get(message.close);
        connections.delete(message.close);
        connection.close();
      }
    });
    if (typeof port.start === "function") port.start();
  };

  const create_port_to_scan_server = (transport) => () => {
    const channel = new MessageChannel();
    if (typeof transport.server_worker === "function") {
      transport.server_worker().postMessage({ connect_port: channel.port1 }, [channel.port1]);
    } else {
      relay_port_to_transport(channel.port1, transport);
    }
    return channel.port2;
  };

  const create_worker_class = (original_worker, location, base_url, bridge_folder_url, port_to_scan_server) => {
    const worker_with_the_bridge = function Worker(script_url, options) {
      if (!new.target) throw new TypeError("Worker needs new");
      const resolved = new URL(String(script_url), base_url());
      const is_bridged =
        (!options || options.type !== "module") &&
        (resolved.protocol === "http:" || resolved.protocol === "https:") &&
        resolved.origin === new URL(location.href).origin;
      if (!is_bridged) return new original_worker(script_url, options);
      const bootstrap = new URL(WORKER_BOOTSTRAP_NAME, resolved);
      bootstrap.search = new URLSearchParams({ script: resolved.href, bridge: bridge_folder_url }).toString();
      const worker = new original_worker(bootstrap.href, options);
      const port = port_to_scan_server();
      worker.postMessage({ [PORT_MESSAGE_KEY]: port }, [port]);
      return worker;
    };
    worker_with_the_bridge.prototype = original_worker.prototype;
    return worker_with_the_bridge;
  };

  const transport_from_options = (scope, options) => {
    if (options.transport) return options.transport;
    if (options.worker) return create_message_port_transport(options.worker);
    if (options.worker_url) {
      const original_worker = scope.Worker;
      return create_lazy_worker_transport(() => new original_worker(options.worker_url, options.worker_options));
    }
    throw new TypeError("scan server bridge: give it a transport, a worker or a worker_url");
  };

  const install = (options) => {
    const scope = options.scope || globalThis;
    if (scope.scan_server_bridge_installed) return scope.scan_server_bridge_installed;
    const location = options.location || scope.location;
    const transport = transport_from_options(scope, options);
    const original_fetch_function = scope.fetch;
    const original_fetch = (input, init) => original_fetch_function.call(scope, input, init);
    const installed = {
      transport,
      original: { fetch: original_fetch_function, EventSource: scope.EventSource, WebSocket: scope.WebSocket, Worker: scope.Worker },
    };
    scope.fetch = bridge.create_bridged_fetch(transport, location, original_fetch);
    scope.EventSource = bridge.create_event_source_class(transport, location, original_fetch, installed.original.EventSource);
    scope.WebSocket = bridge.create_web_socket_class(transport, location, installed.original.WebSocket);
    const document_or_null = options.document || scope.document || null;
    const bridge_folder_url = options.bridge_folder_url || (loaded_from_url ? new URL(".", loaded_from_url).href : null);
    if (typeof installed.original.Worker === "function" && document_or_null !== null && bridge_folder_url !== null) {
      const base_url = () => document_or_null.baseURI || location.href;
      scope.Worker = create_worker_class(installed.original.Worker, location, base_url, bridge_folder_url, create_port_to_scan_server(transport));
    }
    scope.scan_server_bridge_installed = installed;
    return installed;
  };

  const install_in_worker = (scope) => {
    const transport = create_message_port_transport(null);
    const take_port = (event) => {
      const message = event.data;
      if (message === null || typeof message !== "object" || !(PORT_MESSAGE_KEY in message)) return;
      event.stopImmediatePropagation();
      scope.removeEventListener("message", take_port);
      transport.attach(message[PORT_MESSAGE_KEY]);
    };
    scope.addEventListener("message", take_port);
    return install({ scope, transport });
  };

  const same_origin_url_or_null = (text, origin_url) => {
    try {
      const url = new URL(text, origin_url);
      return url.origin === new URL(origin_url).origin ? url.href : null;
    } catch (error) {
      return null;
    }
  };

  const run_worker_bootstrap = (scope, import_scripts) => {
    const parameters = new URLSearchParams(scope.location.search);
    const script_url = same_origin_url_or_null(parameters.get("script") || "", scope.location.href);
    if (script_url === null) throw new TypeError("bridge_worker.js needs a same-origin script");
    install_in_worker(scope);
    import_scripts(script_url);
  };

  Object.assign(bridge, {
    create_message_port_transport,
    create_lazy_worker_transport,
    relay_port_to_transport,
    install,
    install_in_worker,
    run_worker_bootstrap,
    WORKER_BOOTSTRAP_NAME,
  });
}
