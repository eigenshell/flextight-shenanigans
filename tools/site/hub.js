// SPDX-License-Identifier: GPL-2.0-or-later
{
  const site = JSON.parse(document.getElementById("site-data").textContent);
  const views = [...document.querySelectorAll("[data-view]")].map((section) => section.dataset.view);
  const start_view = "overview";
  const escape_text = (text) => String(text ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));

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

  const tile = (value, label) => `<div class="tile"><b>${escape_text(value)}</b><span>${escape_text(label)}</span></div>`;
  const roadmap_tiles = { open: "…", flight: "…" };
  const render_tiles = () => {
    const tour = site.tour || { passed: 0, total: 0 };
    document.getElementById("ov-tiles").innerHTML = [
      tile(roadmap_tiles.flight, "roadmap items in flight"),
      tile(roadmap_tiles.open, "roadmap items open"),
      tile(site.merges.length ? "#" + site.merges[0].number : "—", "last merge to main"),
      tile(tour.total ? tour.passed + " of " + tour.total : "—", "scan client screens passing"),
      tile(site.film_stocks, "film stocks fitted"),
    ].join("");
  };

  document.addEventListener("roadmap-counts", (event) => {
    roadmap_tiles.open = String(event.detail.open);
    roadmap_tiles.flight = String(event.detail.flight);
    render_tiles();
  });

  document.getElementById("stamp").textContent = "Built from main " + site.commit_short + " · " + site.commit_date;
  document.getElementById("ov-merges").innerHTML = site.merges.slice(0, 14).map((merge) =>
    `<li><span class="n">#${escape_text(merge.number)}</span><span>${escape_text(merge.title)}</span><span class="d">${escape_text(merge.date)}</span></li>`).join("");
  render_tiles();
  let scan_server_worker = null;
  window.scan_server_host = () => {
    if (scan_server_worker === null) {
      scan_server_worker = new Worker("scanner/server_worker.js", { type: "module" });
    }
    const channel = new MessageChannel();
    scan_server_worker.postMessage({ connect_port: channel.port1 }, [channel.port1]);
    return channel.port2;
  };

  const scan_client_frame = document.getElementById("scan-client-frame");
  for (const button of document.querySelectorAll("#scan-client-tabs button")) {
    button.addEventListener("click", () => {
      for (const other of document.querySelectorAll("#scan-client-tabs button")) {
        other.setAttribute("aria-pressed", String(other === button));
      }
      scan_client_frame.dataset.src = button.dataset.frameSrc;
      scan_client_frame.setAttribute("src", button.dataset.frameSrc);
    });
  }
  window.addEventListener("hashchange", show_view_named_in_hash);
  show_view_named_in_hash();
}
