// SPDX-License-Identifier: GPL-2.0-or-later
{
  const site = JSON.parse(document.getElementById("site-data").textContent);
  const views = [...document.querySelectorAll("[data-view]")].map((section) => section.dataset.view);
  const start_view = "scan-client";

  const show_view_named_in_hash = () => {
    const wanted = location.hash.slice(1);
    const current = views.includes(wanted) ? wanted : start_view;
    for (const section of document.querySelectorAll("[data-view]")) {
      const is_current = section.dataset.view === current;
      section.hidden = !is_current;
      const frame = section.querySelector("iframe[data-src]");
      if (is_current && frame && !frame.getAttribute("src")) frame.setAttribute("src", frame.dataset.src);
    }
    for (const link of document.querySelectorAll("#tabs a")) {
      if (link.getAttribute("href") === "#" + current) link.setAttribute("aria-current", "page");
      else link.removeAttribute("aria-current");
    }
  };

  document.getElementById("stamp").textContent = "Built from main " + site.commit_short + " · " + site.commit_date;
  let scan_server_worker = null;
  window.scan_server_host = () => {
    if (scan_server_worker === null) {
      const film = site.has_film ? "?film=film.json" : "";
      scan_server_worker = new Worker("scanner/server_worker.js" + film, { type: "module" });
    }
    const channel = new MessageChannel();
    scan_server_worker.postMessage({ connect_port: channel.port1 }, [channel.port1]);
    return channel.port2;
  };

  window.addEventListener("hashchange", show_view_named_in_hash);
  show_view_named_in_hash();
}
