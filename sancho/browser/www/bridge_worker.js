// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
{
  const bridge_script_names = ["http_client.js", "event_source.js", "web_socket.js", "page_bridge.js"];
  const bridge_folder_url = new URL(new URLSearchParams(self.location.search).get("bridge") || "", self.location.href);
  if (bridge_folder_url.origin !== self.location.origin) throw new TypeError("bridge_worker.js needs a same-origin bridge folder");
  importScripts(...bridge_script_names.map((name) => new URL(name, bridge_folder_url).href));
  globalThis.scan_server_bridge.run_worker_bootstrap(self, importScripts);
}
