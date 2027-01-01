// SPDX-License-Identifier: GPL-2.0-or-later
import { neverAnswered } from "./standin.mjs";

const PRIVATE_STORAGE = "opfs/";
const LEAST_ROOM_BYTES = 1 << 16;
const answeredInALaterTurn = () => new Promise(setImmediate);
const failure = (name, why) => new DOMException(why, name);

const folderNode = (name, path) => ({ name, path, children: new Map(), isGone: false });
const fileNode = (name, path) => ({ name, path, bytes: new Uint8Array(0), version: 0, openedTimes: 0, isOpenedAlone: false, isGone: false });
const isFolder = (node) => !!node.children;

const isArrayBuffer = (data) => Object.prototype.toString.call(data) === "[object ArrayBuffer]";
const isBytesOrText = (data) => typeof data === "string" || ArrayBuffer.isView(data) || isArrayBuffer(data);
const isPlainObject = (data) =>
  typeof data === "object" && data !== null && !ArrayBuffer.isView(data) && !isArrayBuffer(data) && !(data instanceof Blob);
const bytesOf = (data) => {
  if (typeof data === "string") return new Uint8Array(Buffer.from(data));
  if (ArrayBuffer.isView(data)) return new Uint8Array(data.buffer, data.byteOffset, data.byteLength).slice();
  if (isArrayBuffer(data)) return new Uint8Array(data).slice();
  throw new TypeError("neither text nor bytes: " + data);
};
const resized = (bytes, length) => {
  const other = new Uint8Array(length);
  other.set(bytes.subarray(0, length));
  return other;
};
const replaceContent = (node, bytes) => {
  node.bytes = bytes;
  node.version++;
};

class FileAsItWas extends File {
  #node;
  #visit;
  #version;
  constructor(parts, node, visit, version) {
    super(parts, node.name);
    this.#node = node;
    this.#visit = visit;
    this.#version = version;
  }
  async #sayWhenItCannotBeRead() {
    await this.#visit.step("content", { path: this.#node.path });
    if (this.#node.isGone) throw failure("NotFoundError", this.#node.path + " was removed");
    if (this.#node.version !== this.#version) throw failure("NotReadableError", this.#node.path + " was written after getFile()");
  }
  async arrayBuffer() {
    await this.#sayWhenItCannotBeRead();
    return super.arrayBuffer();
  }
  async text() {
    await this.#sayWhenItCannotBeRead();
    return super.text();
  }
  async bytes() {
    return new Uint8Array(await this.arrayBuffer());
  }
  stream() {
    const read = () => this.arrayBuffer();
    return new ReadableStream({
      async start(controller) {
        try {
          const bytes = new Uint8Array(await read());
          if (bytes.length) controller.enqueue(bytes);
          controller.close();
        } catch {
          controller.error(new TypeError("network error"));
        }
      },
    });
  }
  slice(from, to) {
    return new FileAsItWas([super.slice(from, to)], this.#node, this.#visit, this.#version);
  }
}

class FileHandle {
  kind = "file";
  constructor(node, visit) {
    Object.assign(this, { node, visit, name: node.name });
  }
  async getFile() {
    await this.visit.step("read", this.node);
    return new FileAsItWas([this.node.bytes], this.node, this.visit, this.node.version);
  }
  async createWritable(options = {}) {
    const { node, visit } = this;
    visit.refuseOthers("createWritable option", options, ["keepExistingData"]);
    await visit.step("open", node);
    if (node.isOpenedAlone) throw failure("NoModificationAllowedError", node.path + " is open");
    const letGo = visit.hold(node);
    let content = options.keepExistingData ? node.bytes.slice() : new Uint8Array(0),
      cursor = 0,
      whyItIsOver = null,
      lastStep = Promise.resolve();
    const inTurn = (what, change) => {
      const step = lastStep.then(() => doStep(what, change));
      lastStep = step.catch(() => {});
      return step;
    };
    const doStep = async (what, change) => {
      if (whyItIsOver) throw whyItIsOver;
      try {
        await visit.step(what, node);
        await change();
      } catch (error) {
        whyItIsOver = error;
        letGo();
        throw error;
      }
    };
    const writeAt = (position, bytes) => {
      if (visit.disk.isFull(node.path)) throw failure("QuotaExceededError", "no room for " + node.path);
      if (position + bytes.length > content.length) content = resized(content, position + bytes.length);
      content.set(bytes, position);
      cursor = position + bytes.length;
    };
    return visit.strict("writable file", {
      async write(given) {
        const isCommand = isPlainObject(given);
        if (isCommand) {
          visit.refuseOthers("write command", given, ["type", "position", "data"]);
          if (given.type !== "write") visit.refuse("write command " + given.type);
        }
        const data = isCommand ? given.data : given;
        if (!isBytesOrText(data) && !(data instanceof Blob)) visit.refuse("write of " + data);
        const bytes = data instanceof Blob ? data.arrayBuffer().then(bytesOf) : bytesOf(data);
        await inTurn("write", async () => writeAt((isCommand ? given.position : null) ?? cursor, await bytes));
      },
      truncate: (size) => inTurn("write", () => {
        content = resized(content, size);
        cursor = Math.min(cursor, size);
      }),
      close: () => inTurn("close", () => {
        whyItIsOver = new TypeError(node.path + " is closed");
        letGo();
        replaceContent(node, content);
        visit.disk.log.push("close " + node.path);
      }),
      async abort() {
        whyItIsOver ??= new TypeError(node.path + " was aborted");
        letGo();
      },
    });
  }
  async createSyncAccessHandle(options = {}) {
    const { node, visit } = this;
    visit.refuseOthers("createSyncAccessHandle option", options, []);
    await visit.step("open", node);
    if (node.openedTimes) throw failure("NoModificationAllowedError", node.path + " is open");
    const letGo = visit.hold(node, true);
    let room = node.bytes,
      { length } = room;
    const show = () => replaceContent(node, room.subarray(0, length));
    return visit.strict("sync access handle", {
      getSize: () => length,
      flush() {},
      close: letGo,
      truncate(size) {
        length = size;
        show();
      },
      read(into, { at }) {
        const found = room.subarray(at, Math.min(length, at + into.length));
        into.set(found);
        return found.length;
      },
      write(bytes, { at }) {
        const end = at + bytes.length;
        if (visit.disk.isFull(node.path)) throw failure("QuotaExceededError", "no room for " + node.path);
        if (end > room.length) {
          const larger = new Uint8Array(Math.max(end, room.length * 2, LEAST_ROOM_BYTES));
          larger.set(room.subarray(0, length));
          room = larger;
        }
        room.set(bytes, at);
        length = Math.max(length, end);
        show();
        return bytes.length;
      },
    });
  }
  async isSameEntry(other) {
    return other.node === this.node;
  }
}

class FolderHandle {
  kind = "directory";
  constructor(node, visit) {
    Object.assign(this, { node, visit, name: node.name });
  }
  async entry(name, options = {}, isFolderWanted) {
    const { node, visit } = this,
      path = node.path + name;
    visit.refuseOthers("option of a file or folder", options, ["create"]);
    await visit.step("get", { path });
    if (node.isGone) throw failure("NotFoundError", node.path + " is gone");
    if (!node.children.has(name)) {
      if (!options.create) throw failure("NotFoundError", path + " is not there");
      node.children.set(name, isFolderWanted ? folderNode(name, path + "/") : fileNode(name, path));
    }
    const found = node.children.get(name);
    if (isFolder(found) !== isFolderWanted) throw failure("TypeMismatchError", path);
    return visit.handleOf(found);
  }
  getDirectoryHandle(name, options) {
    return this.entry(name, options, true);
  }
  getFileHandle(name, options) {
    return this.entry(name, options, false);
  }
  async removeEntry(name, options = {}) {
    const { node, visit } = this;
    visit.refuseOthers("removeEntry option", options, ["recursive"]);
    await visit.step("remove", { path: node.path + name });
    const found = node.children.get(name);
    if (!found) throw failure("NotFoundError", node.path + name + " is not there");
    if (someNodeIn(found, ({ openedTimes }) => openedTimes)) throw failure("NoModificationAllowedError", found.path + " is open");
    if (isFolder(found) && found.children.size && !options.recursive)
      throw failure("InvalidModificationError", found.path + " is not empty");
    node.children.delete(name);
    someNodeIn(found, (gone) => void (gone.isGone = true));
    visit.disk.log.push("remove " + found.path);
  }
  async *entries() {
    await this.visit.step("list", this.node);
    for (const [name, node] of [...this.node.children]) yield [name, this.visit.handleOf(node)];
  }
  async *keys() {
    for await (const [name] of this.entries()) yield name;
  }
  async *values() {
    for await (const [, handle] of this.entries()) yield handle;
  }
  async isSameEntry(other) {
    return other.node === this.node;
  }
  async queryPermission() {
    return this.visit.disk.permission;
  }
  async requestPermission() {
    return (this.visit.disk.permission = "granted");
  }
}
const someNodeIn = (node, isWanted) =>
  !!isWanted(node) || (isFolder(node) && [...node.children.values()].some((child) => someNodeIn(child, isWanted)));

class Visit {
  #held = new Set();
  #isOver = false;
  constructor(disk, { refuse, closedToOthers }) {
    Object.assign(this, { disk, refuse, strict: closedToOthers });
  }
  refuseOthers(what, given, known) {
    for (const name of Object.keys(given)) if (!known.includes(name)) this.refuse(what + " " + name);
  }
  handleOf(node) {
    return this.strict("file handle", isFolder(node) ? new FolderHandle(node, this) : new FileHandle(node, this));
  }
  async step(what, node) {
    if (this.#isOver) return neverAnswered();
    this.disk.steps++;
    await answeredInALaterTurn();
    if (this.disk.before) await this.disk.before(what, node.path);
    if (this.#isOver) return neverAnswered();
    if (node.isGone) throw failure("NotFoundError", node.path + " is gone");
  }
  hold(node, isAlone = false) {
    node.openedTimes++;
    node.isOpenedAlone = isAlone;
    const letGo = () => {
      if (!this.#held.delete(letGo)) return;
      node.openedTimes--;
      node.isOpenedAlone = false;
    };
    this.#held.add(letGo);
    return letGo;
  }
  end() {
    this.#isOver = true;
    for (const letGo of [...this.#held]) letGo();
  }
}

export class Disk {
  library = folderNode("lib", "");
  privateStorage = folderNode("", PRIVATE_STORAGE);
  permission = "granted";
  steps = 0;
  isLibraryRemembered = false;
  local = {};
  session = {};
  before = null;
  isFull = () => false;
  log = [];
  browser = {};
  #visits = new Set();
  visit(standIns) {
    const visit = new Visit(this, standIns);
    this.#visits.add(visit);
    return visit;
  }
  letGo(visitOrUndefined) {
    for (const visit of visitOrUndefined ? [visitOrUndefined] : [...this.#visits]) {
      visit.end();
      this.#visits.delete(visit);
    }
  }
  #rootAndNames(path) {
    const isPrivate = path.startsWith(PRIVATE_STORAGE);
    return [isPrivate ? this.privateStorage : this.library, path.slice(isPrivate ? PRIVATE_STORAGE.length : 0).split("/")];
  }
  at(path) {
    const [root, names] = this.#rootAndNames(path);
    return names.filter(Boolean).reduce((node, name) => node?.children?.get(name), root);
  }
  put(path, data = "") {
    const [root, names] = this.#rootAndNames(path),
      fileName = names.pop();
    let folder = root;
    for (const name of names) {
      if (!folder.children.has(name)) folder.children.set(name, folderNode(name, folder.path + name + "/"));
      folder = folder.children.get(name);
    }
    if (!fileName) return;
    if (!folder.children.has(fileName)) folder.children.set(fileName, fileNode(fileName, folder.path + fileName));
    replaceContent(folder.children.get(fileName), bytesOf(isPlainObject(data) ? JSON.stringify(data, null, 2) + "\n" : data));
  }
  bytes(path) {
    const node = this.at(path);
    if (!node || isFolder(node)) throw new Error("no file " + path);
    return node.bytes;
  }
  text(path) {
    return Buffer.from(this.bytes(path)).toString();
  }
  json(path) {
    return JSON.parse(this.text(path));
  }
  ls(path = "") {
    const files = [],
      top = this.at(path);
    if (top) someNodeIn(top, (node) => void (isFolder(node) || files.push(node.path)));
    return files.sort();
  }
  copy() {
    const copy = new Disk();
    for (const root of [this.library, this.privateStorage])
      someNodeIn(root, (node) => void (node === root || copy.put(node.path, node.bytes)));
    return Object.assign(copy, { local: { ...this.local }, session: { ...this.session },
      isLibraryRemembered: this.isLibraryRemembered, permission: this.permission });
  }
}
