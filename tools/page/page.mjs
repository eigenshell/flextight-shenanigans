// SPDX-License-Identifier: GPL-2.0-or-later
import { spawn } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { createServer } from "node:http";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, "..", "..");
const SESSION_DIR = process.env.PAGE_SESSION_DIR || join(HERE, ".session");
const STATE_FILE = join(SESSION_DIR, "state.json");
const FEATURES_FILE = join(HERE, "features.json");
const SERVER = join(ROOT, "sancho", "posix", "ftwebd_simulated");
const WWW = join(ROOT, "quixote", "www");
const START_WAIT_MS = 20000;
const STEP_WAIT_MS = 10000;
const IS_SHOWN_AND_HAS_NO_WORK = `document.readyState === "complete" && (typeof calls === "undefined" ||
  (!calls.size && !workUnderWay.size && !!document.querySelector("nav [aria-current=page]")))`;
const IS_ROOT_AS_IN_A_CI_CONTAINER = process.getuid && process.getuid() === 0;
const NETWORK_FAILURE = "log: Failed to load resource";
const VIEWPORTS = {
  desktop: { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false },
  phone: { width: 390, height: 844, deviceScaleFactor: 2, mobile: true },
  laptop125: { width: 1536, height: 850, deviceScaleFactor: 1.25, mobile: false },
  laptop150: { width: 1280, height: 690, deviceScaleFactor: 1.5, mobile: false },
};
const CHROME_CANDIDATES = ["chromium", "chromium-browser", "google-chrome", "google-chrome-stable"];

const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

function findChrome() {
  for (const dir of (process.env.PATH || "").split(":")) {
    for (const name of CHROME_CANDIDATES) {
      if (existsSync(join(dir, name))) return join(dir, name);
    }
  }
  throw new Error("no chromium on PATH");
}

async function waitForLine(child, pattern, what) {
  let seen = "";
  return await new Promise((done, fail) => {
    const timer = setTimeout(() => fail(new Error(what + " did not start: " + seen.slice(-500))), START_WAIT_MS);
    const take = (chunk) => {
      seen += chunk.toString();
      const found = seen.match(pattern);
      if (found) {
        clearTimeout(timer);
        done(found);
      }
    };
    child.stdout.on("data", take);
    child.stderr.on("data", take);
    child.on("exit", (code) => fail(new Error(what + " exited " + code + ": " + seen.slice(-500))));
  });
}

const SITE_TYPES = {
  ".html": "text/html; charset=utf-8", ".js": "text/javascript", ".mjs": "text/javascript",
  ".css": "text/css", ".json": "application/json", ".wasm": "application/wasm",
  ".png": "image/png", ".svg": "image/svg+xml", ".txt": "text/plain; charset=utf-8",
};

function serveSiteFolder(folder) {
  const site = createServer((request, reply) => {
    const path = decodeURIComponent(new URL(request.url, "http://site").pathname);
    const file = resolve(folder, "." + (path.endsWith("/") ? path + "index.html" : path));
    if (!file.startsWith(resolve(folder)) || !existsSync(file)) {
      reply.writeHead(404).end();
      return;
    }
    const type = SITE_TYPES[file.slice(file.lastIndexOf("."))] || "application/octet-stream";
    reply.writeHead(200, { "Content-Type": type, "Cache-Control": "no-store" }).end(readFileSync(file));
  });
  const port = new Promise((done) => site.listen(0, "127.0.0.1", () => done(site.address().port)));
  return { server: { kill: () => site.close() }, port };
}

function startServer(box) {
  if (process.env.PAGE_SITE_DIR) return serveSiteFolder(resolve(process.env.PAGE_SITE_DIR));
  if (!existsSync(SERVER)) throw new Error("build it first: make -C sancho/posix ftwebd_simulated");
  if (!existsSync(join(WWW, "ftweb.wasm"))) throw new Error("build it first: make -C quixote/engine www");
  const server = spawn(SERVER, ["--port", "0", "--www", WWW], {
    cwd: box,
    env: { ...process.env, FTIO_FAKE_DEVS: "micro-scan", FTIO_FAKE_IMAGE: "", FTIO_FAKE_LOG: join(box, "cdb.log") },
  });
  return { server, port: waitForLine(server, /ftwebd: https?:\/\/[^:]+:(\d+)\//, "ftwebd_simulated").then((m) => Number(m[1])) };
}

function startChrome(profile) {
  const chrome = spawn(findChrome(), [
    "--headless=new", "--remote-debugging-port=0", "--user-data-dir=" + profile,
    "--no-first-run", "--no-default-browser-check", "--disable-gpu", "--disable-features=BackForwardCache",
    ...(IS_ROOT_AS_IN_A_CI_CONTAINER ? ["--no-sandbox"] : []), "about:blank",
  ]);
  return { chrome, wsUrl: waitForLine(chrome, /DevTools listening on (ws:\/\/\S+)/, "chromium").then((m) => m[1]) };
}

class Cdp {
  constructor(url) {
    this.socket = new WebSocket(url);
    this.next = 0;
    this.waiting = new Map();
    this.listeners = [];
    this.socket.onmessage = (event) => {
      const message = JSON.parse(event.data);
      if (message.id && this.waiting.has(message.id)) {
        const [done, fail] = this.waiting.get(message.id);
        this.waiting.delete(message.id);
        if (message.error) fail(new Error(message.error.message));
        else done(message.result);
      } else {
        for (const listen of this.listeners) listen(message);
      }
    };
  }

  opened() {
    return new Promise((done, fail) => {
      this.socket.onopen = done;
      this.socket.onerror = () => fail(new Error("CDP socket failed"));
    });
  }

  send(method, params = {}, sessionId) {
    const id = ++this.next;
    return new Promise((done, fail) => {
      this.waiting.set(id, [done, fail]);
      this.socket.send(JSON.stringify({ id, method, params, sessionId }));
    });
  }
}

class Session {
  constructor(cdp, sessionId, url) {
    this.cdp = cdp;
    this.sessionId = sessionId;
    this.url = url;
    this.problems = [];
    this.fetches = new Set();
    cdp.listeners.push((message) => {
      if (message.sessionId !== sessionId) return;
      if (message.method === "Network.requestWillBeSent" && message.params.type === "Fetch") {
        this.fetches.add(message.params.requestId);
      } else if (["Network.loadingFinished", "Network.loadingFailed"].includes(message.method) ||
                 (message.method === "Network.responseReceived" && message.params.response.status >= 400)) {
        this.fetches.delete(message.params.requestId);
      } else if (message.method === "Runtime.exceptionThrown") {
        const detail = message.params.exceptionDetails;
        this.problems.push("exception: " + ((detail.exception && detail.exception.description) || detail.text));
      } else if (message.method === "Runtime.consoleAPICalled" && message.params.type === "error") {
        this.problems.push("console.error: " + message.params.args.map((a) => a.value ?? a.description).join(" "));
      } else if (message.method === "Log.entryAdded" && message.params.entry.level === "error") {
        this.problems.push("log: " + message.params.entry.text + (message.params.entry.url ? " " + message.params.entry.url : ""));
      }
    });
  }

  send(method, params) {
    return this.cdp.send(method, params, this.sessionId);
  }

  async evaluate(expression) {
    const result = await this.send("Runtime.evaluate", { expression, awaitPromise: true, returnByValue: true });
    if (result.exceptionDetails) {
      throw new Error((result.exceptionDetails.exception && result.exceptionDetails.exception.description) || result.exceptionDetails.text);
    }
    return result.result.value;
  }

  async until(expression, what, waitMs = STEP_WAIT_MS, isReady = () => true) {
    const started = Date.now();
    do {
      const answer = await this.evaluate(expression).catch(() => false);
      if (answer && isReady()) return answer;
      await this.evaluate("new Promise(requestAnimationFrame)").catch(() => sleep(10));
    } while (Date.now() - started < waitMs);
    throw new Error("timed out waiting for " + what);
  }

  atRest() {
    return this.until(IS_SHOWN_AND_HAS_NO_WORK, "the page to be at rest", STEP_WAIT_MS, () => !this.fetches.size);
  }

  async open(where) {
    const target = where.startsWith("http") ? where : this.url + (where.startsWith("#") ? where : "#" + where);
    await this.send("Page.navigate", { url: target === this.url + "#" ? this.url : target });
    await this.atRest();
    return { at: await this.evaluate("location.href") };
  }

  async viewport(kind) {
    const metrics = VIEWPORTS[kind];
    if (!metrics) throw new Error("viewport: one of " + Object.keys(VIEWPORTS).join(", "));
    await this.send("Emulation.setDeviceMetricsOverride", metrics);
    await this.send("Emulation.setTouchEmulationEnabled", { enabled: metrics.mobile });
    return { viewport: kind };
  }

  async click(name) {
    const box = await this.until("(" + FIND_BY_NAME + ")(" + JSON.stringify(name) + ")", "a control named " + JSON.stringify(name), this.waitMs);
    for (const type of ["mouseMoved", "mousePressed", "mouseReleased"]) {
      await this.send("Input.dispatchMouseEvent", { type, x: box.x, y: box.y, button: "left", clickCount: 1 });
    }
    await this.atRest();
    return { clicked: box.name };
  }

  async type(name, text) {
    await this.click(name);
    await this.send("Input.insertText", { text });
    return { typed: text.length };
  }

  snapshot() {
    return this.evaluate("(" + SNAPSHOT + ")()");
  }

  async screenshot(path) {
    const shot = await this.send("Page.captureScreenshot", { format: "png" });
    mkdirSync(dirname(resolve(path)), { recursive: true });
    writeFileSync(path, Buffer.from(shot.data, "base64"));
    return { screenshot: resolve(path) };
  }

  takeProblems() {
    return this.problems.splice(0);
  }
}

const FIND_BY_NAME = `(wanted) => {
  const want = wanted.trim().toLowerCase();
  const nameOf = (el) => (el.getAttribute("aria-label") || el.textContent || el.title || el.value || "").replace(/\\s+/g, " ").trim();
  const shown = (el) => el.getClientRects().length > 0 && getComputedStyle(el).visibility !== "hidden";
  const all = [...document.querySelectorAll("button, a, [role=button], input, select, summary, label")].filter(shown);
  const el = all.find((e) => nameOf(e).toLowerCase() === want) || all.find((e) => nameOf(e).toLowerCase().includes(want));
  if (!el) return null;
  el.scrollIntoView({ block: "center" });
  const r = el.getBoundingClientRect();
  const x = r.left + r.width / 2, y = r.top + r.height / 2, hit = document.elementFromPoint(x, y);
  if (el.disabled || !hit || !(el.contains(hit) || hit.contains(el))) return null;
  return { name: nameOf(el), x, y };
}`;

const SNAPSHOT = `() => {
  const shown = (el) => el.getClientRects().length > 0 && getComputedStyle(el).visibility !== "hidden";
  const text = (el) => (el.getAttribute("aria-label") || el.textContent || "").replace(/\\s+/g, " ").trim();
  const screen = [...document.querySelectorAll("main")].find(shown);
  return {
    url: location.href,
    screen: screen ? screen.id : null,
    current: text(document.querySelector("nav [aria-current=page]") || document.body).slice(0, 40),
    headings: [...document.querySelectorAll("h1, h2, h3")].filter(shown).map(text),
    buttons: [...document.querySelectorAll("button, [role=button]")].filter(shown).map((b) => ({
      name: text(b).slice(0, 60), disabled: !!b.disabled, pressed: b.getAttribute("aria-pressed") })),
    selects: [...document.querySelectorAll("select")].filter(shown).map((s) => ({
      name: s.getAttribute("aria-label") || s.id, value: s.value, options: s.options.length })),
    links: [...document.querySelectorAll("a")].filter(shown).map(text).filter(Boolean),
    status: [...document.querySelectorAll("#st, #rst, .err")].filter(shown).map(text).filter(Boolean),
    overflowsSideways: document.scrollingElement.scrollWidth > innerWidth + 1,
  };
}`;

const PROOF_KINDS = {
  shown: (s) => "(() => { const e = document.querySelector(" + JSON.stringify(s) + "); return !!e && e.getClientRects().length > 0; })()",
  hidden: (s) => "(() => { const e = document.querySelector(" + JSON.stringify(s) + "); return !e || e.getClientRects().length === 0; })()",
  text: (t) => "document.body.innerText.toLowerCase().includes(" + JSON.stringify(t.toLowerCase()) + ")",
  atLeast: ([s, n]) => "document.querySelectorAll(" + JSON.stringify(s) + ").length >= " + Number(n),
  enabled: (s) => "(() => { const e = document.querySelector(" + JSON.stringify(s) + "); return !!e && !e.disabled; })()",
  disabled: (s) => "(() => { const e = document.querySelector(" + JSON.stringify(s) + "); return !!e && e.disabled; })()",
  current: (t) => "(document.querySelector('nav [aria-current=page]') || {textContent: ''}).textContent.toLowerCase().includes(" + JSON.stringify(t.toLowerCase()) + ")",
  fitsWidth: () => "document.scrollingElement.scrollWidth <= innerWidth + 1",
  fitsScreen: () => "document.scrollingElement.scrollWidth <= innerWidth + 1 && document.scrollingElement.scrollHeight <= innerHeight + 1",
  noneClipped: (s) => "[...document.querySelectorAll(" + JSON.stringify(s) + ")].filter((e) => e.getClientRects().length > 0).every((e) => e.scrollWidth <= e.clientWidth + 1 && e.scrollHeight <= e.clientHeight + 1)",
};

const SCROLLING_PARTS = `() => [...document.querySelectorAll("body *")].filter((el) => {
  if (!el.getClientRects().length) return false;
  const style = getComputedStyle(el), scrolls = (o) => o === "auto" || o === "scroll";
  return (scrolls(style.overflowY) && el.scrollHeight > el.clientHeight + 1) ||
    (scrolls(style.overflowX) && el.scrollWidth > el.clientWidth + 1);
}).map((el) => el.tagName.toLowerCase() + (el.id ? "#" + el.id : "") + (el.classList.length ? "." + [...el.classList].join(".") : ""))`;

async function runStep(session, step) {
  const [kind, value] = Object.entries(step)[0];
  switch (kind) {
    case "open": return session.open(value);
    case "click": return session.click(value);
    case "viewport": return session.viewport(value);
    case "type": return session.type(value[0], value[1]);
    default: throw new Error("unknown step " + kind);
  }
}

async function checkFeature(session, feature, shots) {
  const failures = [];
  let readyMs = null;
  await session.send("Page.navigate", { url: "about:blank" });
  await session.send("Storage.clearDataForOrigin", { origin: new URL(session.url).origin, storageTypes: "all" });
  session.takeProblems();
  session.waitMs = feature.waitMs;
  await session.viewport("desktop");
  const started = Date.now();
  try {
    for (const step of feature.reach) await runStep(session, step);
    for (const proof of feature.proves) {
      const [kind, value] = Object.entries(proof)[0];
      if (!PROOF_KINDS[kind]) throw new Error("unknown proof " + kind);
      const holds = await session.until(PROOF_KINDS[kind](value), kind + " " + JSON.stringify(value), session.waitMs).then(() => true, () => false);
      if (!holds) failures.push(kind + " " + JSON.stringify(value));
    }
    await session.atRest();
    const nested = await session.evaluate("(" + SCROLLING_PARTS + ")()");
    if (nested.length) {
      failures.push("a scrollbar inside the page: " + nested.join(", ") +
                    ": make the part fit its box (no overflow auto or scroll on a part); only the page scrolls");
    }
    readyMs = Date.now() - started;
    if (feature.withinMs && readyMs > feature.withinMs) {
      failures.push("ready in " + readyMs + " ms, budget " + feature.withinMs + " ms");
    }
  } catch (error) {
    failures.push(error.message);
  }
  const problems = session.takeProblems();
  const network = problems.filter((p) => p.startsWith(NETWORK_FAILURE));
  failures.push(...problems.filter((p) => !p.startsWith(NETWORK_FAILURE)));
  const shot = join(shots, feature.name + ".png");
  await session.screenshot(shot);
  return { feature: feature.name, ok: failures.length === 0, readyMs, failures, network, screenshot: shot };
}

async function check(session, [mapFile, ...names], shots) {
  const map = JSON.parse(readFileSync(mapFile, "utf8"));
  const chosen = names.length ? map.features.filter((f) => names.includes(f.name)) : map.features;
  const unknown = names.filter((n) => !map.features.some((f) => f.name === n));
  if (unknown.length) throw new Error("not in the feature map: " + unknown.join(", "));
  const results = [];
  for (const feature of chosen) results.push(await checkFeature(session, feature, shots));
  return { ok: results.every((r) => r.ok), results };
}

async function daemon() {
  mkdirSync(SESSION_DIR, { recursive: true });
  const box = mkdtempSync(join(tmpdir(), "page-box-"));
  const profile = mkdtempSync(join(tmpdir(), "page-chrome-"));
  const { server, port } = startServer(box);
  const { chrome, wsUrl } = startChrome(profile);
  const cdp = new Cdp(await wsUrl);
  await cdp.opened();
  const pageUrl = "http://127.0.0.1:" + (await port) + "/";
  const { targetId } = await cdp.send("Target.createTarget", { url: "about:blank" });
  const { sessionId } = await cdp.send("Target.attachToTarget", { targetId, flatten: true });
  const session = new Session(cdp, sessionId, pageUrl);
  for (const domain of ["Page", "Runtime", "Log", "Network"]) await session.send(domain + ".enable");
  await session.viewport("desktop");
  const stop = () => {
    for (const child of [chrome, server]) child.kill();
    for (const dir of [box, profile]) rmSync(dir, { recursive: true, force: true });
    rmSync(STATE_FILE, { force: true });
    process.exit(0);
  };
  const handlers = {
    open: ([where = "#"]) => session.open(where),
    click: ([name]) => session.click(name),
    type: ([name, text]) => session.type(name, text),
    viewport: ([kind]) => session.viewport(kind),
    snapshot: () => session.snapshot(),
    screenshot: ([path = "page.png"]) => session.screenshot(path),
    console: () => ({ problems: session.takeProblems() }),
    eval: ([expression]) => session.evaluate(expression),
    check: (names) => check(session, names, join(SESSION_DIR, "shots")),
    stop: () => ({ stopping: true }),
  };
  const control = createServer((request, response) => {
    let body = "";
    request.on("data", (chunk) => (body += chunk));
    request.on("end", async () => {
      const { command, args } = JSON.parse(body);
      let reply;
      try {
        if (!handlers[command]) throw new Error("unknown command " + command);
        reply = { ok: true, result: await handlers[command](args || []) };
      } catch (error) {
        reply = { ok: false, error: error.message };
      }
      response.end(JSON.stringify(reply));
      if (command === "stop") setTimeout(stop, 50);
    });
  });
  control.listen(0, "127.0.0.1", () => {
    writeFileSync(STATE_FILE, JSON.stringify({ control: control.address().port, page: pageUrl, pid: process.pid }));
  });
  for (const signal of ["SIGINT", "SIGTERM"]) process.on(signal, stop);
}

async function send(command, args) {
  if (!existsSync(STATE_FILE)) throw new Error("no page session: node tools/page/page.mjs start");
  const { control } = JSON.parse(readFileSync(STATE_FILE, "utf8"));
  const reply = await fetch("http://127.0.0.1:" + control + "/", { method: "POST", body: JSON.stringify({ command, args }) });
  return reply.json();
}

async function start() {
  if (existsSync(STATE_FILE)) {
    const running = await send("snapshot", []).catch(() => null);
    if (running && running.ok) return { ok: true, result: { already: JSON.parse(readFileSync(STATE_FILE, "utf8")).page } };
    rmSync(STATE_FILE, { force: true });
  }
  mkdirSync(SESSION_DIR, { recursive: true });
  spawn(process.execPath, [fileURLToPath(import.meta.url), "daemon"], { detached: true, stdio: "ignore" }).unref();
  const started = Date.now();
  while (Date.now() - started < START_WAIT_MS) {
    if (existsSync(STATE_FILE)) return { ok: true, result: { page: JSON.parse(readFileSync(STATE_FILE, "utf8")).page } };
    await sleep(100);
  }
  return { ok: false, error: "the page session did not start" };
}

const USAGE = `usage: node tools/page/page.mjs <command>
  start                     fake scanner + headless chromium, kept running
  open [#hash|feature url]  load the page (default: the scan screen)
  click <name>              click the visible control with that name
  type <name> <text>        click a field, then type into it
  viewport <kind>           desktop 1280x900, phone 390x844, laptop125 1536x850, laptop150 1280x690
  snapshot                  what is on screen: screen, headings, controls, status
  screenshot [file.png]     a PNG of the viewport
  console                   errors and exceptions since the last ask
  eval <expression>         run JavaScript in the page
  check [feature ...]       run the feature map (all, or the named ones)
  stop                      end the session`;

const [command, ...args] = process.argv.slice(2);
if (command === "daemon") {
  await daemon();
} else if (!command || command === "help") {
  console.log(USAGE);
} else {
  const mapFile = resolve(process.env.PAGE_FEATURES || FEATURES_FILE);
  const sent = command === "check" ? [mapFile, ...args] : args;
  const reply = command === "start" ? await start() : await send(command, sent);
  console.log(JSON.stringify(reply.ok ? reply.result : { error: reply.error }, null, 2));
  const failed = !reply.ok || (command === "check" && !reply.result.ok);
  process.exitCode = failed ? 1 : 0;
}
