// SPDX-License-Identifier: GPL-2.0-or-later
import { neverAnswered } from "./standin.mjs";

const FREE_SPACE = { quota: 1e12, usage: 0 };
const NARROW_WINDOW = "(max-width:700px)";
let browsersSoFar = 0;

export function createLocks({ standIn }, page) {
  const { browser } = page.disk;
  browser.lockPrefix ??= "browser" + ++browsersSoFar + ":";
  const { lockPrefix } = browser,
    ofThisBrowser = (locks) =>
      locks.filter(({ name }) => name.startsWith(lockPrefix)).map((lock) => ({ ...lock, name: lock.name.slice(lockPrefix.length) }));
  return standIn("navigator.locks", {
    async request(name, optionsOrRun, run = optionsOrRun) {
      const options = run === optionsOrRun ? {} : optionsOrRun,
        answer = await navigator.locks.request(lockPrefix + name, options, (lock) => Promise.race([run(lock), page.whenClosed]));
      return page.isClosed ? neverAnswered() : answer;
    },
    async query() {
      const { held, pending } = await navigator.locks.query();
      return { held: ofThisBrowser(held), pending: ofThisBrowser(pending) };
    },
  });
}

export function createNavigator({ standIn }, { disk, visit, locks, gpuOrNull, isInAWorker }) {
  const members = {
    locks,
    gpu: gpuOrNull ?? undefined,
    userAgent: "node",
    userAgentData: undefined,
    deviceMemory: undefined,
    storage: standIn("navigator.storage", {
      getDirectory: async () => visit.handleOf(disk.privateStorage),
      persist: async () => true,
      estimate: async () => ({ ...FREE_SPACE }),
    }),
  };
  if (!isInAWorker)
    members.wakeLock = standIn("navigator.wakeLock", {
      request: async () => standIn("wake lock", { addEventListener() {}, release: async () => {} }),
    });
  return standIn("navigator", members);
}

export const createStorage = ({ refuse }, disk, which) => {
  const kept = disk[which],
    setItem = (key, value) => {
      if (disk.isFull(which + "Storage")) throw new DOMException("no room for " + key, "QuotaExceededError");
      kept[key] = String(value);
    };
  return new Proxy(kept, {
    get(_, name) {
      if (name === "getItem") return (key) => kept[key] ?? null;
      if (name === "setItem") return setItem;
      if (name === "removeItem") return (key) => void delete kept[key];
      return typeof name === "symbol" ? kept[name] : refuse("storage." + name);
    },
    set: (_, name) => refuse("storage." + String(name) + " = …"),
  });
};

export function createDatabase({ standIn }, disk, visit) {
  const answered = (what, answer) => {
    const request = standIn(what, { result: undefined, error: null, onsuccess: null, onerror: null, onupgradeneeded: null });
    queueMicrotask(() => {
      request.result = answer();
      request.onsuccess?.();
    });
    return request;
  };
  const store = standIn("database store", {
    get: (key) => answered("request", () =>
      key === "library" && disk.isLibraryRemembered ? visit.handleOf(disk.library) : undefined),
    put: (_, key) => answered("request", () => void (disk.isLibraryRemembered ||= key === "library")),
    delete: () => answered("request", () => undefined),
  });
  const database = standIn("database", {
    transaction() {
      const transaction = standIn("database transaction", { objectStore: () => store, oncomplete: null, onerror: null });
      setImmediate(() => transaction.oncomplete?.());
      return transaction;
    },
  });
  return standIn("indexedDB", { open: () => answered("open request", () => database) });
}

export function createLocation({ standIn }, { base, search, hash, hashChanged }) {
  const entries = [hash];
  let shown = 0;
  const showNext = (next) => entries.splice(++shown, Infinity, next);
  const location = standIn("location", {
    get hash() {
      return entries[shown];
    },
    set hash(wanted) {
      const name = String(wanted).replace(/^#/, ""),
        next = name && "#" + name;
      if (next === entries[shown]) return;
      showNext(next);
      hashChanged();
    },
    search,
    protocol: "http:",
    host: new URL(base).host,
  });
  const history = standIn("history", {
    replaceState(state, title, address) {
      entries[shown] = String(address).replace(/^[^#]*/, "");
    },
    pushState(state, title, address) {
      showNext(String(address).replace(/^[^#]*/, ""));
    },
    back() {
      const left = entries[shown];
      shown = Math.max(0, shown - 1);
      if (entries[shown] !== left) hashChanged();
    },
  });
  return { location, history };
}

export function createDrawing({ refuse, standIn }, PageElement) {
  class ImageData {
    constructor(data, width, height) {
      if (data.length !== width * height * 4) throw new RangeError("not " + width + "x" + height + " pixels: " + data.length + " bytes");
      Object.assign(this, { data, width, height });
    }
  }
  return {
    ImageData,
    OffscreenCanvas: function (width, height) {
      return Object.assign(new PageElement("canvas"), { width, height });
    },
    createImageBitmap: async (source) =>
      source instanceof ImageData
        ? standIn("bitmap", { width: source.width, height: source.height, naturalWidth: undefined, naturalHeight: undefined, close() {} })
        : refuse("createImageBitmap of anything but pixels"),
  };
}

export function createWindowMeasures({ refuse, standIn, standInClass }, { isSmall }) {
  class Observer extends standInClass("observer") {
    observe() {}
    unobserve() {}
    disconnect() {}
  }
  return {
    ResizeObserver: Observer,
    IntersectionObserver: Observer,
    matchMedia: (query) => (query === NARROW_WINDOW ? standIn("media query", { matches: isSmall }) : refuse("matchMedia " + query)),
    scrollX: 0,
    scrollY: 0,
    scrollTo() {},
    innerWidth: isSmall ? 390 : 1000,
    innerHeight: 900,
    devicePixelRatio: 1,
  };
}

export const createSilentEvents = ({ standInClass }) =>
  class extends standInClass("EventSource") {
    static CLOSED = 2;
    readyState = 1;
    onopen = null;
    onerror = null;
    addEventListener() {}
    close() {}
  };
