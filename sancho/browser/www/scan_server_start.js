// SPDX-License-Identifier: GPL-2.0-or-later
{
  const find_port_to_a_server_the_parent_page_runs = () => {
    try {
      if (window.parent === window || typeof window.parent.scan_server_host !== "function") return null;
      return window.parent.scan_server_host();
    } catch (error) {
      return null;
    }
  };

  const port = find_port_to_a_server_the_parent_page_runs();
  if (port !== null) {
    scan_server_bridge.install({ worker: port });
    addEventListener("pagehide", () => port.postMessage({ close_all: true }));
  } else {
    scan_server_bridge.install({ worker_url: "server_worker.js", worker_options: { type: "module" } });
  }
}
