// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const LG_PAGE = 500;
const LG_CELL = 2000;
const LG_END = { cut_off: " · the end of the file is cut off", malformed: " · the rest of the file is damaged and cannot be read" };
const LG_CSS = `#lg-dlg{background:var(--paper);color:var(--ink);border:var(--b);box-shadow:12px 12px 0 var(--ink);padding:18px;width:min(96vw,1100px);max-height:92vh}
#lg-dlg::backdrop{background:#0006}#lg-dlg .row{margin-bottom:12px}#lg-title{margin:0;font:900 17px var(--d);flex:1;overflow-wrap:anywhere}
#lg-dlg select,#lg-dlg .tog{flex:none;min-height:36px;max-width:100%}#lg-topic{width:340px}#lg-dlg label{max-width:100%;border:0;min-height:0;gap:8px}
#lg-wrap{max-height:40vh;overflow:auto;border:var(--b);background:var(--plate)}#lg-wrap table{font-size:12px}
#lg-wrap td,#lg-wrap th{padding:4px 6px;vertical-align:top;overflow-wrap:anywhere}#lg-wrap td:not(:last-child){white-space:nowrap}
#lg-wrap td:last-child{width:100%}.lg-date{display:block;font-weight:700}#lg-wrap .lg-day td+td{padding-top:calc(4px + 1lh)}
#lg-wrap tr[data-id]{cursor:pointer}#lg-wrap tr.on{background:var(--yel)}#lg-wrap tr:focus-visible{outline-offset:-4px}
#lg-dlg button.lg-more{margin:10px 0}.lg-pair{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1fr);gap:14px}
.lg-pair b{display:block;margin-bottom:4px}.lg-pair ol{list-style:none;margin:0;padding:0;max-height:22vh;overflow:auto;font-size:12px;border:var(--b);background:var(--plate)}
.lg-pair ol:empty{display:none}#lg-pick{max-height:25vh;overflow:auto;margin:0 0 10px;padding:6px;border:var(--b);background:var(--plate);font-size:12px;overflow-wrap:anywhere;white-space:pre-wrap}.lg-pair li{padding:3px 6px;border-bottom:3px dashed #0003;overflow-wrap:anywhere;white-space:pre-wrap;cursor:pointer}
@media(max-width:700px){.lg-pair{grid-template-columns:minmax(0,1fr)}#lg-wrap thead{display:none}#lg-wrap :is(table,tbody){display:block}#lg-wrap tr{display:grid;grid-template-columns:auto minmax(0,1fr)}
#lg-wrap td:last-child{grid-column:1/-1}#lg-wrap td:not(:last-child){border:0;padding-bottom:0;overflow:hidden;text-overflow:ellipsis}#lg-wrap .lg-day td:last-child{padding-top:4px}}`;
const lgView = { request: 0, error: null, end: "", entries: [], labels: null, at: new Map(), causes: [], followers: [], visible: [], hiddenScannerLines: 0, shown: 0, picked: -1, led: [], next: [], ledShown: 0, nextShown: 0 };

function logViewTime(t) {
  const d = new Date(t),
    p = (n, w = 2) => String(n).padStart(w, "0");
  if (!Number.isFinite(d.getTime())) return "";
  return p(d.getFullYear(), 4) + "-" + p(d.getMonth() + 1) + "-" + p(d.getDate()) + " " + p(d.getHours()) + ":" +
    p(d.getMinutes()) + ":" + p(d.getSeconds()) + "." + p(d.getMilliseconds(), 3);
}
function logViewFramesOf(e) {
  const f = Array.isArray(e.frames) ? e.frames : [e.frame];
  return f.filter((n) => Number.isFinite(n)).map(String);
}
function logViewLabelsOf(entries) {
  const firstFrames = [...new Set(entries.map((e) => e.first_frame).filter(Number.isFinite))].sort((a, b) => b - a),
    changesByFrame = new Map(),
    change = (n, at, number) => changesByFrame.set(n, [...(changesByFrame.get(n) || []), { at, number }]);
  entries.forEach((e, at) => {
    if (e.topic === "start.scan") for (const [n, number] of Object.entries(e.numbers || {})) change(Number(n), at, number);
    if (e.topic === "frame.numbered") change(e.frame, at, e.number);
    if (e.topic === "frame.number_given_back") change(e.frame, at + 1, null);
  });
  const letterOrNull = (n) => {
    const first = firstFrames.find((firstFrame) => firstFrame <= n);
    return first === undefined ? null : letterOfPlace(n - first);
  };
  return {
    labelAt: (at) => (n) => (changesByFrame.get(n) || []).findLast((c) => c.at <= at)?.number ?? letterOrNull(n) ?? n,
    everyLabelOf(n) {
      const letter = letterOrNull(n),
        number = (changesByFrame.get(n) || []).at(-1)?.number ?? null;
      return number !== null && letter !== null ? number + " (" + letter + ")" : String(number ?? letter ?? n);
    },
  };
}
const logViewSentence = (at) => logSentence(lgView.entries[at], lgView.labels.labelAt(at));
const logViewFrameNames = (e, labelOf) =>
  Object.fromEntries([["frame", e.frame], ["frames", e.frames]].filter(([, value]) => value !== undefined)
    .map(([name, value]) => [name, Array.isArray(value) ? value.map((n) => labelOf(n)) : labelOf(value)]));
const logViewDetails = (e, labelOf) =>
  Object.keys(e).filter((name) => !["id", "t", "topic", "cause"].includes(name)).map((name) => logDetail(name, { ...e, ...logViewFrameNames(e, labelOf) }[name])).join("\n");
function logViewDateAndTime(e, earlierOrNull) {
  const [date, time] = logViewTime(e.t).split(" "),
    isNewDate = !!time && !(earlierOrNull && logViewTime(earlierOrNull.t).startsWith(date));
  return { date: isNewDate ? date + " " : "", time: time || "" };
}
function logViewIndexOf(entries) {
  const at = new Map(),
    causes = entries.map(() => []),
    followers = entries.map(() => []);
  entries.forEach((e, i) => at.set(e.id, i));
  entries.forEach((e, i) => {
    if (!Array.isArray(e.cause)) return;
    for (const c of e.cause) {
      const j = at.get(c);
      if (j === undefined || j === i) continue;
      causes[i].push(j);
      followers[j].push(i);
    }
  });
  return { at, causes, followers };
}
function logViewReach(from, edges) {
  const seen = new Uint8Array(edges.length),
    stack = [from],
    found = [];
  seen[from] = 1;
  while (stack.length)
    for (const j of edges[stack.pop()])
      if (!seen[j]) {
        seen[j] = 1;
        found.push(j);
        stack.push(j);
      }
  return found.sort((a, b) => a - b);
}
function logViewOptions(select, first, values) {
  select.replaceChildren();
  for (const [value, text] of [["", first], ...values]) {
    const o = document.createElement("option");
    o.value = value;
    o.textContent = text;
    select.append(o);
  }
}
function logViewDialog() {
  if ($("lg-dlg")) return $("lg-dlg");
  const style = document.createElement("style");
  style.textContent = LG_CSS;
  document.head.append(style);
  const d = document.createElement("dialog");
  d.id = "lg-dlg";
  d.innerHTML =
    '<div class="row"><h3 id="lg-title"></h3><button id="lg-close">Close</button></div>' +
    '<div class="row"><label>Topic <select id="lg-topic"></select></label>' +
    '<label>Frame <select id="lg-frame"></select></label><button class="tog" id="lg-scanner" aria-pressed="false">Scan server lines</button><span id="lg-count" class="note"></span></div>' +
    '<div id="lg-wrap"><table><thead><tr><th>Time</th><th>Topic</th><th>What</th></tr></thead><tbody id="lg-rows"></tbody></table></div>' +
    '<button id="lg-more" class="lg-more">Show more</button>' +
    '<p id="lg-pick" tabindex="0" hidden></p><div class="lg-pair"><div><b>What led to it</b><ol id="lg-led"></ol><button id="lg-led-more" class="lg-more">Show more</button></div>' +
    '<div><b>What followed</b><ol id="lg-next"></ol><button id="lg-next-more" class="lg-more">Show more</button></div></div>';
  document.body.append(d);
  $("lg-close").onclick = () => d.close();
  d.onclose = logViewRelease;
  $("lg-topic").onchange = $("lg-frame").onchange = logViewFilter;
  toggleWire($("lg-scanner"), logViewFilter);
  $("lg-more").onclick = () => logViewRows(lgView.shown + LG_PAGE);
  $("lg-led-more").onclick = () => logViewList("led", lgView.ledShown + LG_PAGE);
  $("lg-next-more").onclick = () => logViewList("next", lgView.nextShown + LG_PAGE);
  $("lg-rows").onclick = (ev) => {
    const row = ev.target.closest("tr");
    if (row) logViewPick(row.dataset.id);
  };
  $("lg-rows").onkeydown = logViewKey;
  for (const id of ["lg-led", "lg-next"]) {
    $(id).onclick = (ev) => {
      const item = ev.target.closest("li");
      if (item) logViewPick(item.dataset.id);
    };
    $(id).onkeydown = logViewKey;
  }
  return d;
}
function logViewKey(ev) {
  if (ev.key !== "Enter" && ev.key !== " ") return;
  const item = ev.target.closest("tr,li");
  if (!item) return;
  ev.preventDefault();
  logViewPick(item.dataset.id);
}
function logViewCap(text) {
  return text.length > LG_CELL ? text.slice(0, LG_CELL) + "\u2026" : text;
}
function logViewRelease() {
  if ($("lg-dlg").open) return;
  Object.assign(lgView, { entries: [], at: new Map(), causes: [], followers: [], visible: [], led: [], next: [], picked: -1 });
  for (const id of ["lg-rows", "lg-led", "lg-next"]) $(id).replaceChildren();
  $("lg-pick").hidden = true;
}
function logViewRowOf(i, earlierOrUndefined) {
  const e = lgView.entries[i],
    { date, time } = logViewDateAndTime(e, lgView.entries[earlierOrUndefined]),
    tr = document.createElement("tr");
  tr.dataset.id = e.id;
  tr.tabIndex = 0;
  tr.classList.toggle("on", i === lgView.picked);
  for (const text of [time, logTopicWords(e.topic, e), logViewCap(logViewSentence(i))]) {
    const td = document.createElement("td");
    td.textContent = text;
    tr.append(td);
  }
  if (date) {
    const day = document.createElement("span");
    day.className = "lg-date";
    day.textContent = date;
    tr.firstChild.prepend(day);
    tr.className += " lg-day";
  }
  return tr;
}
function logViewRows(upTo) {
  const body = $("lg-rows"),
    total = lgView.visible.length,
    upper = Math.min(upTo, total);
  if (upTo <= LG_PAGE) {
    body.replaceChildren();
    $("lg-wrap").scrollTop = 0;
  }
  const rows = [];
  for (let k = body.children.length; k < upper; k++) rows.push(logViewRowOf(lgView.visible[k], lgView.visible[k - 1]));
  body.append(...rows);
  lgView.shown = upper;
  $("lg-more").hidden = upper >= total;
  $("lg-count").textContent = (upper < total ? upper + " of " + total : total) + (total === 1 ? " line" : " lines") +
    (total + lgView.hiddenScannerLines < lgView.entries.length ? " (of " + lgView.entries.length + ")" : "") +
    (lgView.hiddenScannerLines ? " \u00b7 " + lgView.hiddenScannerLines + " from the scan server hidden" : "") + lgView.end;
}
function logViewFilter() {
  const topic = $("lg-topic").value,
    frame = $("lg-frame").value,
    areScannerLinesHidden = !topic && !toggleOn($("lg-scanner"));
  lgView.visible = [];
  lgView.hiddenScannerLines = 0;
  lgView.entries.forEach((e, i) => {
    const isAsked = (!topic || e.topic === topic) && (!frame || logViewFramesOf(e).includes(frame));
    if (!isAsked) return;
    if (areScannerLinesHidden && e.topic === LOG_RAW_SCANNER_OUTPUT) lgView.hiddenScannerLines++;
    else lgView.visible.push(i);
  });
  logViewRows(LG_PAGE);
}
function logViewList(which, upTo) {
  const ol = $(which === "led" ? "lg-led" : "lg-next"),
    all = lgView[which],
    upper = Math.min(upTo, all.length);
  if (upTo <= LG_PAGE) ol.replaceChildren();
  const items = [];
  for (let k = ol.children.length; k < upper; k++) {
    const e = lgView.entries[all[k]],
      li = document.createElement("li");
    li.dataset.id = e.id;
    li.tabIndex = 0;
    const { date, time } = logViewDateAndTime(e, lgView.entries[k ? all[k - 1] : lgView.picked]);
    li.textContent = logViewCap([date + time, logTopicWords(e.topic, e), logViewSentence(all[k])].filter(Boolean).join("  "));
    items.push(li);
  }
  ol.append(...items);
  ol.dataset.total = all.length;
  lgView[which + "Shown"] = upper;
  $(which === "led" ? "lg-led-more" : "lg-next-more").hidden = upper >= all.length;
}
function logViewPick(id) {
  const i = lgView.at.get(id);
  if (i === undefined) return;
  lgView.picked = i;
  for (const row of $("lg-rows").children) row.classList.toggle("on", row.dataset.id === id);
  lgView.led = logViewReach(i, lgView.causes);
  lgView.next = logViewReach(i, lgView.followers);
  const e = lgView.entries[i],
    pick = $("lg-pick");
  pick.textContent = [[e.id, logViewTime(e.t), e.topic].filter(Boolean).join("  "), logViewDetails(e, lgView.labels.labelAt(i))].filter(Boolean).join("\n");
  pick.hidden = false;
  logViewList("led", LG_PAGE);
  logViewList("next", LG_PAGE);
}
function logViewShow(title, text) {
  const d = logViewDialog();
  const read = text.split("\n").filter(Boolean).map((l) => JSON.parse(l)),
    last = read.at(-1),
    isTheEndSaid = !!last && !("id" in last);
  lgView.end = isTheEndSaid ? LG_END[last.end] : "";
  lgView.entries = isTheEndSaid ? read.slice(0, -1) : read;
  lgView.labels = logViewLabelsOf(lgView.entries);
  Object.assign(lgView, logViewIndexOf(lgView.entries), { picked: -1, led: [], next: [] });
  $("lg-pick").hidden = true;
  $("lg-title").textContent = title;
  const topics = [...new Set(lgView.entries.map((e) => String(e.topic)))].sort(),
    frames = [...new Set(lgView.entries.flatMap(logViewFramesOf))].sort((a, b) => a - b);
  logViewOptions($("lg-topic"), "All topics", topics.map((t) => [t, t + " \u00b7 " + logTopicWords(t)]));
  logViewOptions($("lg-frame"), "All frames", frames.map((f) => [f, lgView.labels.everyLabelOf(Number(f))]));
  toggleSet($("lg-scanner"), false);
  $("lg-scanner").hidden = !topics.includes(LOG_RAW_SCANNER_OUTPUT);
  logViewFilter();
  logViewList("led", LG_PAGE);
  logViewList("next", LG_PAGE);
  if (!d.open) d.showModal();
}
function logViewStale(request) {
  return request !== lgView.request || $("lib").hidden;
}
async function logViewOpen(title, bytes, request = ++lgView.request) {
  const text = await ft("logRead", bytes);
  if (!logViewStale(request)) logViewShow(title, text);
}
function pageSaveText(name, text, type = "text/plain") {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([text], { type }));
  a.download = name;
  a.click();
  clockAfter(60000, () => URL.revokeObjectURL(a.href));
}
async function logExport(scanId, bytes) {
  const lines = (await ft("logRead", bytes)).split("\n").filter(Boolean);
  pageSaveText(scanId + ".log.json", lines.length ? "[\n" + lines.join(",\n") + "\n]\n" : "[]\n", "application/json");
}
function logViewErr(e, name) {
  if (e && e.fromEngine) return e.message;
  if (e && e.name === "NotFoundError") return name + " is not in the scan's folder";
  return libErr(e);
}
function logViewSay(text) {
  const say = $("vw-say");
  lgView.error = { text, before: say.textContent, wasErr: say.classList.contains("err") };
  say.textContent = text;
  say.classList.add("err");
}
function logViewClearSay() {
  const say = $("vw-say"),
    old = lgView.error;
  lgView.error = null;
  if (!old || say.textContent !== old.text) return;
  say.textContent = old.before;
  say.classList.toggle("err", old.wasErr);
}
async function logViewBytesOf(dir, name) {
  return new Uint8Array(await (await (await libFileAt(dir, name)).getFile()).arrayBuffer());
}
function logViewButtons(s, dir) {
  const open = document.createElement("button"),
    save = document.createElement("button");
  open.className = "vw-log-open";
  open.textContent = "Open log";
  save.className = "vw-log-export";
  save.textContent = "Export log";
  open.disabled = save.disabled = !s.logFile || !dir;
  const run = (isOpen) => async () => {
    const request = isOpen ? ++lgView.request : lgView.request;
    logViewClearSay();
    try {
      await scanLogEndsWithin(SCAN_LOG_WAITS_FOR_OTHERS_MOST_MS, Promise.all(s.previews.map((p) => scanLogFlush(p.id))));
      const bytes = await logViewBytesOf(dir, s.logFile);
      await (isOpen ? logViewOpen(s.id, bytes, request) : logExport(s.id, bytes));
    } catch (e) {
      if (!isOpen || !logViewStale(request)) logViewSay(s.id + ": " + logViewErr(e, s.logFile));
    }
  };
  open.onclick = run(true);
  save.onclick = run(false);
  return [open, save];
}
async function logViewFileChosen(ev) {
  const input = ev.target,
    file = input.files[0],
    request = ++lgView.request;
  input.value = "";
  if (!file) return;
  logViewClearSay();
  try {
    await logViewOpen(file.name, new Uint8Array(await file.arrayBuffer()), request);
  } catch (e) {
    if (!logViewStale(request)) logViewSay(file.name + ": " + logViewErr(e, file.name));
  }
}
