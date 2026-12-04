// SPDX-License-Identifier: GPL-2.0-or-later
{
  const LIBRARY_FOLDER_NAME = "library";
  const DOWNLOAD_PANEL_ID = "library-in-browser";

  const open_library_folder = async () => {
    const storage_root = await navigator.storage.getDirectory();
    return storage_root.getDirectoryHandle(LIBRARY_FOLDER_NAME, { create: true });
  };

  const grant_every_permission = () => {
    const handle_class = globalThis.FileSystemHandle && FileSystemHandle.prototype;
    if (!handle_class) return;
    handle_class.queryPermission = async () => "granted";
    handle_class.requestPermission = async () => "granted";
  };

  const list_files_below = async (folder, prefix, found) => {
    for await (const [name, entry] of folder.entries()) {
      const path = prefix + name;
      if (entry.kind === "directory") await list_files_below(entry, path + "/", found);
      else found.push({ path, entry });
    }
    return found;
  };

  const escape_text = (text) => String(text).replace(/[&<>"']/g, (character) =>
    ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[character]));

  const show_download_panel = async () => {
    const panel = document.getElementById(DOWNLOAD_PANEL_ID);
    const list = panel.querySelector("ul");
    const files = await list_files_below(await open_library_folder(), "", []);
    const links = [];
    for (const file of files.sort((a, b) => a.path.localeCompare(b.path))) {
      const blob = await file.entry.getFile();
      links.push(`<li><a href="${URL.createObjectURL(blob)}" download="${escape_text(file.path.replaceAll("/", "_"))}">` +
        `${escape_text(file.path)}</a> <span>${Math.ceil(blob.size / 1024)} KB</span></li>`);
    }
    list.innerHTML = links.length ? links.join("") : "<li>No files yet: scan a strip first.</li>";
    panel.querySelector("div").hidden = false;
  };

  const add_download_panel = () => {
    const panel = document.createElement("aside");
    panel.id = DOWNLOAD_PANEL_ID;
    panel.innerHTML =
      "<button type=\"button\">Library files</button>" +
      "<div hidden><p>This page keeps its library in your browser's own storage. " +
      "Download any file here.</p><ul></ul><button type=\"button\">Close</button></div>";
    const style = document.createElement("style");
    style.textContent =
      `#${DOWNLOAD_PANEL_ID}{position:fixed;right:12px;bottom:12px;z-index:2147483000;font:12px/1.4 system-ui,sans-serif}` +
      `#${DOWNLOAD_PANEL_ID}>button{padding:6px 10px;border:1px solid #222;background:#fff;cursor:pointer}` +
      `#${DOWNLOAD_PANEL_ID}>div{position:absolute;right:0;bottom:36px;width:min(420px,90vw);max-height:60vh;overflow:auto;` +
      "background:#fff;border:1px solid #222;padding:10px;box-shadow:0 4px 16px rgba(0,0,0,.2)}" +
      `#${DOWNLOAD_PANEL_ID} ul{margin:6px 0;padding-left:18px}#${DOWNLOAD_PANEL_ID} li span{color:#666}`;
    const [open_button] = panel.querySelectorAll(":scope > button");
    const close_button = panel.querySelector("div > button");
    open_button.addEventListener("click", () => show_download_panel().catch((error) => {
      panel.querySelector("ul").innerHTML = "<li>" + escape_text(error.message) + "</li>";
      panel.querySelector("div").hidden = false;
    }));
    close_button.addEventListener("click", () => { panel.querySelector("div").hidden = true; });
    document.head.append(style);
    document.body.append(panel);
  };

  const is_in_a_frame_from_another_site = () => {
    if (window.top === window) return false;
    try {
      return window.top.location.href === undefined;
    } catch (error) {
      return true;
    }
  };

  const install_library_in_browser = () => {
    if (!navigator.storage || typeof navigator.storage.getDirectory !== "function") return false;
    if (typeof window.showDirectoryPicker === "function" && is_in_a_frame_from_another_site() === false) return false;
    Object.defineProperty(window, "showDirectoryPicker", {
      value: async () => open_library_folder(), writable: true, configurable: true,
    });
    grant_every_permission();
    if (document.body) add_download_panel();
    else addEventListener("DOMContentLoaded", add_download_panel, { once: true });
    return true;
  };

  install_library_in_browser();
}
