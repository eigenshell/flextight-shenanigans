// SPDX-License-Identifier: GPL-2.0-or-later
import { readFileSync, readdirSync } from "node:fs";
import { join } from "node:path";
import { setFlagsFromString } from "node:v8";
import vm from "node:vm";
import { createDatabase, createDrawing, createLocation, createLocks, createNavigator, createSilentEvents, createStorage,
  createWindowMeasures } from "./browser.mjs";
import { Disk } from "./disk.mjs";
import { createDocument } from "./dom.mjs";
import { ROOT, WWW } from "./server.mjs";
import { createStandIns, neverAnswered } from "./standin.mjs";
export { startServer } from "./server.mjs";

const ENGINE = join(ROOT, "quixote", "engine", "ftweb_on_cpu_for_node_without_webgpu.wasm");
const NOBODY = "http://nobody.invalid";
const NO_SUCH_ADDRESS = "/no-such-address";
const INLINE_SCRIPT = /<script>([\s\S]*?)<\/script>/g;
const DEFERRED_SCRIPT = /<script src="([^"]+)" defer>/g;
const ASKED_AGAIN_AFTER_MS = 2;
const ERRORS_SHOWN_CHARACTERS = 600;
const PAUSES_FOR_LONGER_ARE_NO_WORK_MS = 300;
const TURNS_WITHOUT_A_STEP = 20;
const PRINT_LONG_SIDE_PX = 64;
const mistake = process.env.MISTAKE ? JSON.parse(readFileSync(process.env.MISTAKE, "utf8")) : null;
const sources = new Map();
const scripts = new Map();
setFlagsFromString("--expose-gc");
export const giveBackClosedPages = vm.runInNewContext("gc");
let engineModule = null;
let sayTheMistakeIsLoaded = () => {};

export const placesTheMistakeFits = () =>
  mistake ? readFileSync(join(WWW, mistake.file), "utf8").split(mistake.from).length - 1 : 1;

function sourceOf(file) {
  if (!sources.has(file)) {
    const text = readFileSync(join(WWW, file), "utf8"),
      isMistaken = mistake && mistake.file === file;
    sources.set(file, isMistaken ? text.replace(mistake.from, () => mistake.to) : text);
  }
  return sources.get(file);
}
export const whenTheMistakeIsLoaded = (say) => void (sayTheMistakeIsLoaded = say);
function sourceToRun(file) {
  if (mistake?.file === file) sayTheMistakeIsLoaded();
  return sourceOf(file);
}
function scriptOf(file) {
  if (!scripts.has(file)) scripts.set(file, new vm.Script(sourceToRun(file), { filename: file }));
  return scripts.get(file);
}
const readEngine = () => (engineModule ??= new WebAssembly.Module(readFileSync(ENGINE)));

export const sleep = (ms) => new Promise((done) => setTimeout(done, ms));

export async function until(isDone, what = String(isDone), ms = 8000) {
  const end = performance.now() + ms;
  for (;;) {
    const answer = await isDone();
    if (answer) return answer;
    if (performance.now() > end) throw new Error("not within " + ms + " ms: " + what);
    await sleep(ASKED_AGAIN_AFTER_MS);
  }
}

function createClocks(page) {
  let skippedMs = 0;
  const startedAt = Date.now(),
    running = new Map(),
    nowMs = () => Date.now() + skippedMs,
    isDueWithin = (ms) => ({ dueAt }) => dueAt <= nowMs() + ms;
  class PageDate extends Date {
    constructor(...given) {
      super(...(given.length ? given : [nowMs()]));
    }
    static now() {
      return Math.floor(nowMs());
    }
  }
  const start = (set, isOnce) => (callback, ms = 0, ...args) => {
    if (page.isClosed) return null;
    const fire = () => {
        if (isOnce) stop(timer);
        callback(...args);
      },
      timer = set(fire, ms);
    running.set(timer, { fire, dueAt: isOnce ? nowMs() + ms : Infinity });
    return timer;
  };
  const stop = (timer) => {
    running.delete(timer);
    clearTimeout(timer);
  };
  return {
    stopAll: () => [...running.keys()].forEach(stop),
    isAnyDue: () => [...running.values()].some(isDueWithin(PAUSES_FOR_LONGER_ARE_NO_WORK_MS)),
    advance(ms) {
      skippedMs += ms;
      [...running.values()].filter(isDueWithin(0)).forEach(({ fire }) => fire());
    },
    names: {
      Date: PageDate,
      performance: page.standIns.standIn("performance", { now: () => nowMs() - startedAt }),
      setTimeout: start(setTimeout, true),
      setInterval: start(setInterval, false),
      clearTimeout: stop,
      clearInterval: stop,
    },
  };
}

const NAMED_BY_A_PAGE_SCRIPT = /\b(?:function|class)\s+([\w$]+)|([\w$]+)\s*=(?![=>])/g;
let namesGivenByThePage = null;
function isNamedByThePage(name) {
  namesGivenByThePage ??= new Set(readdirSync(WWW).filter((file) => /\.(js|html)$/.test(file))
    .flatMap((file) => [...sourceOf(file).matchAll(NAMED_BY_A_PAGE_SCRIPT)].map(([, declared, assigned]) => declared ?? assigned)));
  return namesGivenByThePage.has(name);
}

const MAKE_ERRORS_FROM_OUTSIDE_COUNT_AS_ERRORS = `(ErrorOutside, TypeErrorOutside) => {
  const isInstance = Function.prototype[Symbol.hasInstance], outside = new Map([[Error, ErrorOutside], [TypeError, TypeErrorOutside]]);
  Object.defineProperty(Error, Symbol.hasInstance, {
    value(error) { return isInstance.call(this, error) || (outside.has(this) && isInstance.call(outside.get(this), error)); },
  });
}`;

function createWorld({ refuse }, names, namesKnownToBeMissing = []) {
  const world = vm.createContext(vm.constants.DONT_CONTEXTIFY),
    isMissing = (name) => namesKnownToBeMissing.includes(name) || isNamedByThePage(name);
  Object.setPrototypeOf(world, new Proxy(Object.getPrototypeOf(world), {
    get(target, name, receiver) {
      if (typeof name === "symbol" || name in target || isMissing(name)) return Reflect.get(target, name, receiver);
      return refuse("window." + name);
    },
    has: (target, name) => typeof name === "symbol" || name in target || (!isMissing(name) && refuse(name)),
  }));
  for (const [name, value] of Object.entries({ ...names, self: world }))
    Object.defineProperty(world, name, { value, writable: true, configurable: true, enumerable: true });
  vm.runInContext(MAKE_ERRORS_FROM_OUTSIDE_COUNT_AS_ERRORS, world)(Error, TypeError);
  return world;
}

const OF_NODE_ITSELF = { structuredClone, crypto, TextEncoder, TextDecoder, URL, URLSearchParams, Blob, Response, AbortController, DOMException, queueMicrotask };

function createReach(page) {
  const answerOf = (path, options) => {
    if (path === "ftweb.wasm") return new Response(null);
    if (!path.startsWith("/")) return new Response(readFileSync(join(WWW, path)));
    if (!page.server) return new Response('{"error": "no scan server"}', { status: 503 });
    const answered = fetch(page.server.base + path, { ...options, keepalive: undefined }).then(async (answer) => new Response(await answer.blob(), answer));
    if (options.keepalive) page.lastWordHeard = answered.catch(() => {});
    return answered;
  };
  return async (address, options = {}) => {
    if (page.isClosed) return neverAnswered();
    const path = String(address),
      method = options.method ?? "GET",
      goOn = () => answerOf(path, options);
    page.fetched.push(method + " " + path);
    page.unansweredFetches++;
    if (path === "/api/tasks" && method === "POST") page.posted.push(JSON.parse(options.body));
    try {
      const response = (await page.onFetch?.(path, options, goOn)) ?? (await goOn());
      return page.isClosed ? neverAnswered() : response;
    } catch (error) {
      if (page.isClosed) return neverAnswered();
      throw error;
    } finally {
      page.unansweredFetches--;
    }
  };
}

function createConnections(page) {
  const open = new Set();
  class PageSocket extends WebSocket {
    #taps;
    constructor(address) {
      super(address);
      open.add(this);
      this.addEventListener("close", () => open.delete(this));
      this.#taps = page.onSocket?.(this) ?? {};
    }
    set onmessage(listener) {
      super.onmessage = listener && ((event) => {
        const goOn = () => page.isClosed || listener(event);
        if (this.#taps.message) this.#taps.message(event, goOn);
        else goOn();
      });
    }
    send(message) {
      page.fetched.push("WS " + message);
      const isHeldBack = this.#taps.send?.(message) === false;
      if (!isHeldBack) super.send(message);
    }
  }
  class ServerEvents extends EventSource {
    constructor(path) {
      super(page.server.base + (page.onEvents?.(path) === false ? NO_SUCH_ADDRESS : path));
      open.add(this);
    }
  }
  class PageChannel extends MessageChannel {
    constructor() {
      super();
      open.add(this.port1);
    }
  }
  return {
    WebSocket: PageSocket,
    MessageChannel: PageChannel,
    EventSource: page.server ? ServerEvents : createSilentEvents(page.standIns),
    closeAll() {
      for (const connection of open) connection.close();
      open.clear();
    },
  };
}

const printedSmall = (longSidePx) => Math.min(longSidePx, PRINT_LONG_SIDE_PX);
const SMALLER_ARGUMENTS = {
  stripPrint: ([longSidePx, ...rest]) => [printedSmall(longSidePx), ...rest],
  previewPrint: ([frame, longSidePx]) => [frame, printedSmall(longSidePx)],
};
function createWorkerClass(page, namesOf) {
  return class PageWorker {
    onmessage = null;
    onerror = null;
    #world;
    constructor(file) {
      const world = (this.#world = createWorld(page.standIns, namesOf(file), ["document"]));
      world.importScripts = (...files) => files.forEach((imported) => scriptOf(imported).runInContext(world));
      world.postMessage = (message, transfer = []) => {
        const sent = structuredClone(message, { transfer });
        setImmediate(() => page.isClosed || this.onmessage?.({ data: sent }));
      };
      vm.runInContext("(engine) => (WebAssembly.instantiateStreaming = async (response, imports) => " +
        "({ instance: await WebAssembly.instantiate(engine, imports) }))", world)(readEngine());
      scriptOf(file).runInContext(world);
      page.whenClosed.then(() => (this.#world = null));
    }
    postMessage(message, transfer = []) {
      const { op, id } = message,
        args = SMALLER_ARGUMENTS[op]?.(message.a) ?? message.a,
        isEngineCall = !!(op && id),
        sent = structuredClone({ ...message, a: args }, { transfer }),
        goOn = () => page.isClosed || this.#world.onmessage({ data: sent }),
        answer = (given) => setImmediate(() => page.isClosed || this.onmessage({ data: { id, ...given } }));
      if (isEngineCall) page.ops.push(op);
      const held = isEngineCall ? page.onOp?.(op, args, answer) : null;
      if (held === true) return;
      if (held && held.then) held.then(goOn);
      else setImmediate(goOn);
    }
  };
}

function createNames(page, { visit, clocks, connections }) {
  const { standIns, disk, events } = page,
    { standIn } = standIns,
    locks = createLocks(standIns, page),
    reach = createReach(page),
    shared = { ...OF_NODE_ITSELF, ...clocks.names, fetch: reach, MessageChannel: connections.MessageChannel, location: page.location,
      console: standIn("console", { error: (...said) => page.errors.push(said.map((one) => String(one?.stack ?? one)).join(" ")) }) },
    navigatorOf = (gpuOrNull, isInAWorker) => createNavigator(standIns, { disk, visit, locks, gpuOrNull, isInAWorker }),
    eventClasses = Object.fromEntries(Object.entries(events).filter(([name]) => name !== "PageEventTarget")),
    { document, PageElement } = page;
  return {
    ...shared,
    ...eventClasses,
    ...createDrawing(standIns, PageElement),
    ...createWindowMeasures(standIns, page),
    Worker: createWorkerClass(page, (file) => ({ ...shared, navigator: navigatorOf(page.workerGpu, true),
      ...(file === "stream.js" && { WebSocket: connections.WebSocket }) })),
    WebSocket: connections.WebSocket,
    EventSource: connections.EventSource,
    document,
    navigator: navigatorOf(page.gpu, false),
    history: page.history,
    indexedDB: createDatabase(standIns, disk, visit),
    localStorage: createStorage(standIns, disk, "local"),
    sessionStorage: createStorage(standIns, disk, "session"),
    Option: function (text = "", value = undefined) {
      const option = new PageElement("option");
      option.textContent = text;
      if (value !== undefined) option.value = value;
      return option;
    },
    requestAnimationFrame: (draw) => clocks.names.setTimeout(draw, 1),
    cancelAnimationFrame: clocks.names.clearTimeout,
    showDirectoryPicker: async () => visit.handleOf(disk.library),
    confirm(question) {
      page.asked.push(question);
      return true;
    },
    addEventListener: (...args) => page.window.addEventListener(...args),
    removeEventListener: (...args) => page.window.removeEventListener(...args),
    dispatchEvent: (event) => page.window.dispatchEvent(event),
  };
}

const everyPromiseGoesOn = () => new Promise((done) => process.nextTick(done));

async function loadThePage(page) {
  const html = sourceToRun("index.html");
  page.document.load(html);
  for (const [, inline] of html.matchAll(INLINE_SCRIPT)) page.run(inline);
  for (const [, file] of html.matchAll(DEFERRED_SCRIPT)) {
    await everyPromiseGoesOn();
    scriptOf(file).runInContext(page.world);
  }
  const { st } = page.world;
  page.world.st = (text, ...rest) => {
    page.saids.push(text);
    return st(text, ...rest);
  };
  page.document.dispatchEvent(new page.events.Event("DOMContentLoaded"));
}

export async function openPage(options = {}) {
  const { disk = new Disk(), server = null, hash = "", search = "", onFetch = null, onSocket = null, onEvents = null, onOp = null,
    gpu = null, small = false, workerGpu = null, onOpen = null } = options;
  giveBackClosedPages();
  let sayItIsClosed = null;
  const page = { disk, server, onFetch, onSocket, onEvents, onOp, gpu, workerGpu, isSmall: small, isClosed: false,
    posted: [], fetched: [], ops: [], saids: [], asked: [], errors: [], unknownCalls: [], unansweredFetches: 0, lastWordHeard: null,
    whenClosed: new Promise((closed) => (sayItIsClosed = closed)) };
  page.standIns = createStandIns((unknown) => {
    page.unknownCalls.push(unknown);
    page.errors.push(unknown);
  });
  const visit = disk.visit(page.standIns),
    clocks = createClocks(page),
    connections = createConnections(page);
  Object.assign(page, createLocation(page.standIns, { base: server?.base ?? NOBODY, search, hash,
    hashChanged: () => clocks.names.setTimeout(() => page.window.dispatchEvent(new page.events.Event("hashchange"))) }));
  Object.assign(page, createDocument(page.standIns, page));
  page.world = createWorld(page.standIns, createNames(page, { visit, clocks, connections }));
  page.world.window = page.world;

  page.run = (js) => {
    if (page.isClosed) throw new Error("the page is closed: " + js);
    return vm.runInContext(js, page.world);
  };
  page.$ = (id) => page.document?.getElementById(id);
  page.text = (id) => page.$(id)?.textContent ?? "";
  page.said = () => page.text("rst") || page.text("st");
  page.log = () => page.run('logLines.join("\\n")');
  page.go = (address) => void (page.location.hash = address);
  page.key = (key, fields = {}) => {
    for (const type of ["keydown", "keyup"])
      page.document.activeElement.dispatchEvent(new page.events.KeyboardEvent(type, { key, bubbles: true, cancelable: true, ...fields }));
  };
  page.until = (isDone, what = String(isDone), ms = undefined) => {
    const knownSoFar = page.unknownCalls.length,
      isDoneOrMissesACall = () => {
        if (page.unknownCalls.length > knownSoFar) throw new Error(page.unknownCalls.at(-1) + ", while waiting for: " + what);
        return typeof isDone === "string" ? page.run(isDone) : isDone();
      };
    return until(isDoneOrMissesACall, what, ms).catch((error) => {
      const errors = page.errors.join(" ; ").slice(0, ERRORS_SHOWN_CHARACTERS);
      throw new Error(error.message + " | the page says: " + page.said() + (errors && " | its errors: " + errors), { cause: error });
    });
  };
  page.advance = clocks.advance;
  page.noMoreWork = async () => {
    for (let quietTurns = 0, before = null; quietTurns < TURNS_WITHOUT_A_STEP; ) {
      await new Promise(setImmediate);
      const steps = [disk.steps, page.ops.length, page.fetched.length].join();
      quietTurns = steps === before && !page.unansweredFetches && !clocks.isAnyDue() ? quietTurns + 1 : 0;
      before = steps;
    }
  };
  page.close = () => {
    if (page.isClosed) return;
    page.isClosed = true;
    sayItIsClosed();
    clocks.stopAll();
    connections.closeAll();
    disk.letGo(visit);
    page.world = page.document = page.window = page.PageElement = null;
  };
  page.reload = async (changed = {}) => {
    if (!page.isClosed) page.window.dispatchEvent(new page.events.Event("pagehide"));
    page.close();
    await new Promise(setImmediate);
    await page.lastWordHeard;
    return openPage({ ...options, disk, onFetch: page.onFetch, onSocket: page.onSocket, onEvents: page.onEvents, onOp: page.onOp,
      hash: page.location.hash, ...changed });
  };
  onOpen?.(page);
  await loadThePage(page);
  return page;
}
