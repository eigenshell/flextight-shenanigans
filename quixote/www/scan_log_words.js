// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const LOG_REASONS = ["refused", "why", "reason", "error"];
const LOG_SPOKEN = ["text", "said"];
const LOG_NOT_A_FIELD = ["id", "t", "topic", "cause", "frame", "frames", "times", "changed", "by"];
const LOG_SHORT_FIELD = 60;
const LOG_TOPIC_SHOWN = 40;
const LOG_RAW_SCANNER_OUTPUT = "scanner.line";

const logIsSaid = (value) =>
  value !== undefined && value !== null && value !== "" && value !== "unknown" && !(Array.isArray(value) && !value.length);
const logPlain = (name) => String(name).replace(/[._]+/g, " ").trim();
function logValue(value) {
  if (typeof value === "string") return value.replace(/\s+/g, " ").trim();
  if (typeof value === "boolean") return value ? "on" : "off";
  if (typeof value === "number") return String(Number.isInteger(value) ? value : Number(value.toPrecision(4)));
  if (Array.isArray(value)) return value.map(logValue).join(", ");
  return JSON.stringify(value) ?? "";
}
const logNamed = (name, value) => (logIsSaid(value) ? name + " " + logValue(value) : "");
const logWithUnit = (value, unit) => (logIsSaid(value) ? logValue(value) + unit : "");
const logCounted = (count, one) => count + " " + one + (count === 1 ? "" : "s");
const logIsOn = (value) => value === true || value === 1;
const logNameOfId = (list, id) =>
  (list || []).find((item) => item.id === id)?.name ?? (typeof id === "string" ? id.replaceAll("-", " ") : id);
const logFilm = (id) => logNameOfId(ems, id),
  logPaper = (id) => logNameOfId(papers, id),
  logPaperOrNone = (id) => (id === "" ? "no paper" : logPaper(id));

const logNoLabels = (n) => n;
function logFrames({ frame, frames }, labelOf = logNoLabels) {
  const numbers = (Array.isArray(frames) && frames.length ? frames : [frame]).filter(Number.isFinite),
    runs = [];
  for (const label of numbers.map((n) => labelOf(n))) {
    const run = runs.at(-1);
    if (run && label === run[1] + 1) run[1] = label;
    else runs.push([label, label]);
  }
  const text = runs.map(([first, last]) => (first === last ? first : first + (last === first + 1 ? ", " : "\u2013") + last)).join(", ");
  return text && (numbers.length === 1 ? "frame " : "frames ") + text;
}
const logBox = (box) => {
  if (!Array.isArray(box) || box.length !== 4 || !box.every(Number.isFinite)) return box;
  const [x, y, width, height] = box.map(Math.round);
  return width + "\u00d7" + height + " at " + x + ", " + y;
};
const logDegrees = (turn) => (Number.isFinite(turn) ? turn + "\u00b0" : turn);
const logOutcome = ({ to, kept }) => (logIsSaid(kept) ? kept : to);
const logChange = (inWords = (value) => value) => (e) => {
  const [from, to] = [e.from, logOutcome(e)].map((value) => (logIsSaid(value) ? logValue(inWords(value)) : ""));
  return [from && to && from !== to ? from + " \u2192 " + to : to || (logIsSaid(e.step) ? logValue(e.step) : from)];
};
const logSlidersMoved = (list) => (e) => {
  const from = Array.isArray(e.from) ? e.from : [],
    to = logOutcome(e);
  if (!Array.isArray(to)) return logChange()(e);
  return PRINT_SLIDERS.filter((slider) => slider.list === list && from[slider.at] !== to[slider.at])
    .map(({ name, at }) => name.toLowerCase() + " " + logChange()({ from: from[at], to: to[at] }));
};
function logBrowser(agent, system) {
  const text = String(agent ?? ""),
    [, name, version] = /(Edg|OPR|Firefox)\w*\/(\d+)/.exec(text) || /(Chrome)\/(\d+)/.exec(text) || [],
    [, safari] = /Version\/(\d+).*Safari/.exec(text) || [],
    browser = name ? ({ Edg: "Edge", OPR: "Opera" }[name] || name) + " " + version : safari ? "Safari " + safari : "",
    [ofTheAgent] = /Windows|Android|iPhone|iPad|Mac OS X|CrOS|Linux/.exec(text) || [],
    on = logIsSaid(system) ? logValue(system) : ofTheAgent;
  return browser && on ? browser + " on " + on : browser || on;
}
function logEstimate(estimates) {
  const seconds = Object.values(estimates || {}).filter(Number.isFinite).reduce((sum, s) => sum + s, 0);
  return seconds && "about " + (seconds < 90 ? Math.round(seconds) + " s" : Math.round(seconds / 60) + " min");
}
const logTask = (e) => logNamed("task", e.task);
const logCropsAsked = (sweep) => Array.isArray(sweep) && logCounted(sweep.length, "crop");
const logFile = (e) => [e.file];
const logSaid = (e) => [e.said];
const logAnswer = (e) => [e.answer];
const logTaskOnly = (e) => [logTask(e)];
const logNothingMore = () => [];
const logStateWords = ({ kind, to }) =>
  logIsSaid(kind) && typeof to === "string"
    ? logPlain(kind) + " " + ({ unknown: "outcome unknown", dropped: "taken off the queue" }[to] || logPlain(to))
    : "task state";

const logNumberOfALetter = (e) => [logNamed("letter", e.letter), logNamed("number", e.number)];

const LOG_TOPICS = new Map(Object.entries({
  "start.page": ["page started", (e) => [e.page, logNamed("scan server", e.scan_server), logBrowser(e.browser, e.system),
    e.in_control === false && "watching only",
    e.can_develop === false && ["cannot develop", e.can_develop_why].filter(logIsSaid).map(logValue).join(": ")]],
  "start.scan": ["scan started", (e) => [e.scan, logNamed("preview", e.preview), logFilm(e.film), logPaper(e.paper), logNamed("holder", e.holder),
    logWithUnit(e.ppi, " ppi"), logIsOn(e.jpeg) && "JPEG", logIsOn(e.probe_focus) && "focus probe", logIsOn(e.skip_development) && "not developed"]],
  "server.restarted": ["scan server restarted", logNothingMore],
  "task.state": ["task state", (e) => [logTask(e), logIsOn(e.found) && "already there"], logStateWords],
  "task.progress": ["progress", (e) => [logIsSaid(e.step) && logPlain(e.step), Number.isFinite(e.tenth) && 10 * e.tenth + " %", logTask(e)]],
  "scan.planned": ["scan planned", (e) => [logEstimate(e.estimate_s)]],
  "scan.queued": ["scan queued", (e) => [logIsOn(e.rescan) && "again", logTask(e)]],
  "scan.not_started": ["scan not started", logNothingMore],
  "scan.start_failed": ["scan start failed", logNothingMore],
  "scan.start_cancelled": ["scan start cancelled", logNothingMore],
  "scan.stop": ["stop pressed", logTaskOnly],
  "scan.not_deleted": ["scan not deleted", logFile],
  "scan.white_clipped": ["white clipped", logSaid],
  "frames.undecided": ["decision taken back", logChange()],
  "frames.matched": ["frames matched", (e) => ["before", "after"].map((when) =>
    e[when] && typeof e[when] === "object" && Object.keys(e[when]).length + " " + when)],
  "frame.detected": ["frame found", (e) => [logBox(e.box), e.type]],
  "frame.numbered": ["frame numbered", logNumberOfALetter],
  "frame.number_given_back": ["frame number given back", logNumberOfALetter],
  "frame.changed": ["frame changed", logChange(logBox)],
  "frame.moved": ["frame moved", (e) => [e.edge === "whole" ? "" : e.edge, ...logChange(logBox)(e)]],
  "frame.split": ["frame split", logNothingMore],
  "frame.merged": ["frames merged", logNothingMore],
  "frame.added": ["frame drawn", logChange(logBox)],
  "edit.undone": ["edit undone", (e) => [e.edit]],
  "edit.redone": ["edit redone", (e) => [e.edit]],
  "frame.decided": ["frame decided", (e) => [...logChange()(e), e.button]],
  "rescan.answered": ["asked to scan again", logAnswer],
  "frame.picked": ["frame picked", (e, labelOf) => [logNamed("frame", logChange((n) => (Number.isFinite(n) ? labelOf(n) : n))(e)[0])]],
  "frame.colour": ["colour", logSlidersMoved("cmyd")],
  "frame.tone": ["tone", logSlidersMoved("tone")],
  "frame.turned": ["frame turned", logChange(logDegrees)],
  "frame.rotation_chosen": ["turned upright", (e) => (e.ran === false ? ["not worked out"] : logChange(logDegrees)(e))],
  "frame.dust": ["dust removal", logChange()],
  "frame.noise_reduction": ["noise reduction", logChange()],
  "frame.probe": ["focus probe", logChange()],
  "frame.fastest": ["fastest scan", logChange()],
  "frame.resolution": ["resolution", (e) => [logWithUnit(logChange()(e)[0], " ppi")]],
  "frame.named": ["frame named", logChange()],
  "film.chosen": ["film chosen", (e) => [...logChange(logFilm)(e),
    e.frames_losing_clicks > 0 && logCounted(e.frames_losing_clicks, "frame") + " lost colour clicks"]],
  "paper.chosen": ["paper chosen", (e) => logChange()({ from: logPaperOrNone(e.from), to: logPaperOrNone(e.to) })],
  "holder.chosen": ["holder chosen", logChange()],
  "holder.decided": ["holder known", (e) => [e.type ?? e.choice, logNamed("code", e.code), e.note]],
  "preview.added": ["preview added", (e) => [logNamed("preview", e.to), logFilm(e.film), logPaper(e.paper), logNamed("holder", e.holder), logIsOn(e.jpeg) && "JPEG"]],
  "preview.again": ["preview again", logNothingMore],
  "preview.saved": ["preview saved", logFile],
  "preview.not_saved": ["preview not saved", logNothingMore],
  "preview.deleted": ["empty preview deleted", (e) => [logNamed("preview", e.preview)]],
  "folder.allow": ["folder access", logAnswer],
  "control.taken": ["take over", logAnswer],
  "control.lost": ["control lost", logNothingMore],
  "queue.cleared": ["queue cleared", logNothingMore],
  "queue.recovered": ["queue recovered", logSaid],
  "retry.cancelled": ["retry cancelled", logTaskOnly],
  "view.zoom": ["zoom", logChange()],
  "view.invert": ["strip shown", logChange()],
  "keys.shown": ["key list", logChange()],
  "keys.layout": ["key layout", logChange()],
  "editor.opened": ["editor opened", logNothingMore],
  "editor.closed": ["editor closed", logNothingMore],
  "editor.compare": ["compare", logChange()],
  "develop.asked": ["develop pressed", logNothingMore],
  "develop.started": ["developing", (e) => [e.file, logIsOn(e.dust) && "dust removal", logIsOn(e.noise_reduction) && "noise reduction"]],
  "develop.done": ["developed", (e) => [e.file, Number.isFinite(e.ms) && logWithUnit(e.ms / 1000, " s")]],
  "develop.failed": ["develop failed", logNothingMore],
  "file.opened": ["file opened", logFile],
  "file.closed": ["file saved", (e) => [e.file, Number.isFinite(e.bytes) && logWithUnit(e.bytes / 1e6, " MB")]],
  "file.dropped": ["file not kept", (e) => [e.file, e.removed === false && "still in the folder"]],
  "writer.waiting": ["saving", (e) => [logWithUnit(e.mb, " MB waiting")],
    ({ full }) => (logIsOn(full) ? "scanner waits for saving" : full === false ? "saving caught up" : "saving")],
  "focus.start": ["focus probe started", (e) => [logCropsAsked(e.sweep), logNamed("expected at", e.expected)]],
  "focus.crop_received": ["focus crop received", (e) => [logNamed("crop", e.task_crop)]],
  "focus.crop": ["focus crop measured", (e) => [logNamed("crop", e.task_crop), logNamed("offset", e.offset), logNamed("sharpness", e.sharpness)]],
  "focus.more": ["more focus crops", (e) => [logCropsAsked(e.sweep)]],
  "focus.chosen": ["focus chosen", (e) => [logNamed("offset", e.offset), logNamed("expected", e.expected)]],
  "focus.not_found": ["focus not found", logNothingMore],
  "focus.failed": ["focus failed", logNothingMore],
  "focus.not_probed": ["focus not probed", (e) => [logNamed("from", e.source), logNamed("offset", e.offset)]],
  "focus.finished_check": ["focus checked", (e) => [Number.isFinite(e.result) ? Math.round(100 * e.result) + " % of the expected sharpness" : "not measured"]],
  "focus.calibration": ["focus calibration", (e) => [logIsSaid(e.said) ? e.said : e.result?.warn === 0 && "no drift"]],
  "focus.map_updated": ["focus map updated", logNothingMore],
  "focus.edge_check": ["film edge checked", (e) => [Array.isArray(e.result?.blocks) &&
    (e.result.blocks.some((block) => block?.verdict === "out") ? "softer than usual" : "")]],
  "focus.crop_kept": ["focus crop saved", logFile],
  "focus.crop_not_kept": ["focus crop not saved", logFile],
  "log.other_file": ["log file unusable", logFile],
  "log.write_failed": ["log not written", logNothingMore],
  "log.dropped": ["log lines lost", (e) => [logWithUnit(e.lines, " lines")]],
  "message": ["message", (e) => [[e.source, e.text].filter(logIsSaid).map(logValue).join(": ")]],
  "request.failed": ["request failed", (e) => [[e.method, e.path, e.status || ""].filter(logIsSaid).map(logValue).join(" ")]],
  "page.error": ["page error", (e) => [e.text, e.where !== "error" && e.where]],
  "engine.slow": ["engine slow", (e) => [e.op, logWithUnit(e.ms, " ms"), e.waiting > 0 && e.waiting + " waiting"]],
  [LOG_RAW_SCANNER_OUTPUT]: ["scan server", (e) => [e.text, logTask(e)]],
}));

const logShortFields = (e) => Object.entries(e).flatMap(([name, value]) => {
  if (!logIsSaid(value) || LOG_NOT_A_FIELD.includes(name) || LOG_REASONS.includes(name)) return [];
  const text = logValue(value);
  if (LOG_SPOKEN.includes(name)) return [text];
  return text.length <= LOG_SHORT_FIELD ? [logPlain(name) + " " + text] : [];
});
function logPartsOf(e, labelOf) {
  const [, partsOf] = LOG_TOPICS.get(e.topic) || [];
  if (!partsOf) return logShortFields(e);
  try {
    return partsOf(e, labelOf).filter((part) => part && logIsSaid(part)).map(logValue);
  } catch {
    return logShortFields(e);
  }
}
function logHowItEnded(e) {
  const reasons = [...new Set(LOG_REASONS.map((name) => e[name]).filter(logIsSaid).map(logValue))],
    isSameAsBefore = logIsSaid(e.to) && JSON.stringify(e.from) === JSON.stringify(logOutcome(e)),
    notDone = e.changed !== false ? "" : isSameAsBefore && !reasons.length ? "nothing changed" : "not done";
  return [[notDone, ...reasons].filter(Boolean).join(": "), e.by === "page" && "by the page", Number.isFinite(e.times) && logCounted(e.times, e.topic === "log.write_failed" ? "time" : "more time")];
}
const logSentence = (e, labelOf = logNoLabels) => [logFrames(e, labelOf), ...logPartsOf(e, labelOf), ...logHowItEnded(e)].filter(Boolean).join(", ");
function logTopicWords(topic, eOrNull = null) {
  const [words, , wordsOf] = LOG_TOPICS.get(topic) || [logPlain(topic)],
    text = eOrNull && wordsOf ? wordsOf(eOrNull) : words;
  return text.length > LOG_TOPIC_SHOWN ? text.slice(0, LOG_TOPIC_SHOWN) + "\u2026" : text;
}
function logDetail(name, value) {
  const text = typeof value === "string" ? value : JSON.stringify(value),
    isPairs = !!value && typeof value === "object" && !Array.isArray(value);
  if (isPairs && text.length > LOG_SHORT_FIELD)
    return [name, ...Object.entries(value).map(([key, item]) => logDetail(key, item))].join("\n").replaceAll("\n", "\n  ");
  return name + (text.includes("\n") ? "\n" : " ") + text;
}
