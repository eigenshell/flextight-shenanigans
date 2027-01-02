// SPDX-License-Identifier: GPL-2.0-or-later
import { createEvents } from "./events.mjs";
import { createSelectors } from "./selectors.mjs";

const HAS_NO_END_TAG = new Set(["br", "img", "input", "hr", "meta", "link", "wbr"]);
const HOLDS_TEXT_ONLY = new Set(["script", "style"]);
const ENDS_THE_ONE_BEFORE_IT = new Set(["li", "tr", "td", "th", "option", "p"]);
const ENTITIES = { amp: "&", lt: "<", gt: ">", quot: '"', apos: "'", nbsp: "\u00a0", middot: "·", times: "×", mdash: "—", hellip: "…" };
const ATTRIBUTES_AS_TEXT = { id: "id", title: "title", className: "class", placeholder: "placeholder", href: "href", src: "src",
  type: "type", alt: "alt", min: "min", max: "max", step: "step", name: "name", rel: "rel", target: "target", download: "download",
  accept: "accept" };
const ATTRIBUTES_AS_YES_OR_NO = ["hidden", "disabled", "selected", "checked", "open"];
const EVERY_ELEMENT_MEASURES = { width: 1000, height: 100 };
const CANVAS_CALLS = ["arc", "beginPath", "clearRect", "clip", "closePath", "drawImage", "fill", "fillRect", "fillText", "lineTo", "moveTo",
  "putImageData", "rect", "restore", "rotate", "save", "scale", "setLineDash", "setTransform", "stroke", "strokeRect", "translate"];
const CANVAS_SETTINGS = { fillStyle: "#000000", strokeStyle: "#000000", lineWidth: 1, globalAlpha: 1, font: "10px sans-serif",
  textAlign: "start", textBaseline: "alphabetic", imageSmoothingEnabled: true };
const HTML_PIECE = /<!--[\s\S]*?-->|<!doctype[^>]*>|<\/([\w-]+)\s*>|<([\w-]+)((?:\s+[\w:-]+(?:=(?:"[^"]*"|'[^']*'|[^\s>]*))?)*)\s*\/?>|([^<]+|<)/gi;
const HTML_ATTRIBUTE = /([\w:-]+)(?:=(?:"([^"]*)"|'([^']*)'|(\S+)))?/g;

const giveOwn = (object, members) => Object.defineProperties(object, Object.getOwnPropertyDescriptors(members));
const kebabCase = (name) => name.replace(/[A-Z]/g, (capital) => "-" + capital.toLowerCase());
const escaped = (text) => text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");

export function createDocument(standIns, { location }) {
  const { refuse, standIn } = standIns;
  const events = createEvents(standIns);
  const window = new events.PageEventTarget();
  const selectorOf = createSelectors(refuse);
  const elementsByTheirId = new Map();
  const unescaped = (text) =>
    text.replace(/&(#x?[\da-f]+|\w+);/gi, (whole, name) => {
      if (name[0] === "#") return String.fromCodePoint(name[1] === "x" ? parseInt(name.slice(2), 16) : Number(name.slice(1)));
      return ENTITIES[name] ?? refuse("the entity " + whole);
    });

  class PageNode extends events.PageEventTarget {
    parentNode = null;
    childNodes = [];
    get parentElement() {
      return this.parentNode instanceof PageElement && this.parentNode !== document ? this.parentNode : null;
    }
    get isConnected() {
      let top = this;
      while (top.parentNode) top = top.parentNode;
      return top === document;
    }
    get firstChild() {
      return this.childNodes[0] ?? null;
    }
    get lastChild() {
      return this.childNodes.at(-1) ?? null;
    }
    get nextSibling() {
      const siblings = this.parentNode ? this.parentNode.childNodes : [];
      return siblings[siblings.indexOf(this) + 1] ?? null;
    }
    remove() {
      const siblings = this.parentNode ? this.parentNode.childNodes : [];
      if (siblings.includes(this)) siblings.splice(siblings.indexOf(this), 1);
      this.parentNode = null;
    }
    insertAt(place, added) {
      let at = place;
      for (const nodeOrText of added) {
        const node = nodeOrText instanceof PageNode ? nodeOrText : new PageText(nodeOrText);
        const isMovedFromBefore = node.parentNode === this && this.childNodes.indexOf(node) < at;
        if (isMovedFromBefore) at--;
        node.remove();
        node.parentNode = this;
        this.childNodes.splice(at++, 0, node);
      }
    }
    before(...added) {
      this.parentNode.insertAt(this.parentNode.childNodes.indexOf(this), added);
    }
    after(...added) {
      this.parentNode.insertAt(this.parentNode.childNodes.indexOf(this) + 1, added);
    }
    replaceWith(...added) {
      this.before(...added);
      this.remove();
    }
    parentOfEvents() {
      return this.parentNode ?? (this === document ? window : null);
    }
  }

  class PageText extends PageNode {
    constructor(text) {
      super();
      this.textContent = text;
    }
    #text = "";
    get textContent() {
      return this.#text;
    }
    set textContent(text) {
      this.#text = String(text);
    }
    get outerHTML() {
      return escaped(this.#text);
    }
  }

  const styleOf = () => {
    const set = {};
    return new Proxy(set, {
      get(_, name) {
        if (name === "setProperty") return (property, value) => void (set[property] = String(value));
        if (name === "removeProperty") return (property) => delete set[property];
        return set[name] ?? "";
      },
      set(_, name, value) {
        set[name] = String(value);
        return true;
      },
    });
  };
  const datasetOf = (attributes) => {
    const attributeOf = (name) => "data-" + kebabCase(String(name));
    return new Proxy({}, {
      get: (_, name) => attributes.get(attributeOf(name)),
      set: (_, name, value) => !!attributes.set(attributeOf(name), String(value)),
      has: (_, name) => attributes.has(attributeOf(name)),
      deleteProperty: (_, name) => attributes.delete(attributeOf(name)) || true,
    });
  };
  const classListOf = (element) => {
    const names = () => new Set(element.className.split(/\s+/).filter(Boolean)),
      write = (all) => (element.className = [...all].join(" "));
    return standIn("classList", {
      add: (...added) => void write(new Set([...names(), ...added])),
      remove: (...removed) => void write([...names()].filter((name) => !removed.includes(name))),
      contains: (name) => names().has(name),
      toggle(name, isWanted = !names().has(name)) {
        if (isWanted) this.add(name);
        else this.remove(name);
        return !!isWanted;
      },
    });
  };
  const canvasContextOf = (canvas) => {
    const drawsNothing = () => {};
    return standIn("canvas context", { canvas, ...CANVAS_SETTINGS, ...Object.fromEntries(CANVAS_CALLS.map((name) => [name, drawsNothing])) });
  };

  class PageElement extends PageNode {
    localName;
    tagName;
    #attributes = new Map();
    #handlers = new Map();
    #typedValue = null;
    #isNoOptionPicked = false;
    #canvasContext = null;
    size = EVERY_ELEMENT_MEASURES;
    scrollTop = 0;
    scrollLeft = 0;
    returnValue = "";
    style = styleOf();
    dataset = datasetOf(this.#attributes);
    classList = classListOf(this);
    constructor(tag) {
      super();
      this.localName = tag.toLowerCase();
      this.tagName = tag.toUpperCase();
      if (this.localName === "canvas") giveOwn(this, { width: 300, height: 150, naturalWidth: undefined, naturalHeight: undefined });
      if (this.localName === "img") giveOwn(this, { width: 0, height: 0, naturalWidth: 0, naturalHeight: 0 });
    }
    handlerOf(type) {
      return this.#handlers.get(type) ?? null;
    }
    setHandlerOf(type, handler) {
      this.#handlers.set(type, handler);
    }
    getAttribute(name) {
      return this.#attributes.get(name) ?? null;
    }
    setAttribute(name, value) {
      this.#attributes.set(name, String(value));
      if (name === "id") elementsByTheirId.set(this.id, (elementsByTheirId.get(this.id) ?? new Set()).add(this));
    }
    hasAttribute(name) {
      return this.#attributes.has(name);
    }
    removeAttribute(name) {
      this.#attributes.delete(name);
    }
    toggleAttribute(name, isWanted = !this.hasAttribute(name)) {
      if (isWanted) this.setAttribute(name, "");
      else this.removeAttribute(name);
      return isWanted;
    }
    get tabIndex() {
      return Number(this.getAttribute("tabindex") ?? -1);
    }
    set tabIndex(index) {
      this.setAttribute("tabindex", index);
    }
    get children() {
      return this.childNodes.filter((node) => node instanceof PageElement);
    }
    get childElementCount() {
      return this.children.length;
    }
    get firstElementChild() {
      return this.children[0] ?? null;
    }
    get lastElementChild() {
      return this.children.at(-1) ?? null;
    }
    get nextElementSibling() {
      const siblings = this.parentNode ? this.parentNode.children : [];
      return siblings[siblings.indexOf(this) + 1] ?? null;
    }
    insertAt(place, added) {
      super.insertAt(place, added);
      if (this.localName === "select") this.#isNoOptionPicked = false;
    }
    append(...added) {
      this.insertAt(this.childNodes.length, added);
    }
    prepend(...added) {
      this.insertAt(0, added);
    }
    appendChild(node) {
      this.append(node);
      return node;
    }
    insertBefore(node, nextOrNull) {
      this.insertAt(nextOrNull ? this.childNodes.indexOf(nextOrNull) : this.childNodes.length, [node]);
      return node;
    }
    replaceChildren(...added) {
      for (const child of [...this.childNodes]) child.remove();
      this.append(...added);
    }
    get textContent() {
      return this.childNodes.map((node) => node.textContent).join("");
    }
    set textContent(text) {
      this.replaceChildren(...(text === "" || text == null ? [] : [String(text)]));
    }
    get innerHTML() {
      return this.childNodes.map((node) => node.outerHTML).join("");
    }
    set innerHTML(html) {
      this.replaceChildren();
      parseInto(this, String(html));
    }
    get outerHTML() {
      const attributes = [...this.#attributes].map(([name, value]) => " " + name + '="' + escaped(value) + '"').join(""),
        start = "<" + this.localName + attributes + ">";
      return HAS_NO_END_TAG.has(this.localName) ? start : start + this.innerHTML + "</" + this.localName + ">";
    }
    *everythingBelow() {
      for (const child of this.childNodes) {
        if (!(child instanceof PageElement)) continue;
        yield child;
        yield* child.everythingBelow();
      }
    }
    matches(selector) {
      return selectorOf(selector)(this);
    }
    querySelectorAll(selector) {
      return [...this.everythingBelow()].filter(selectorOf(selector));
    }
    querySelector(selector) {
      const isWanted = selectorOf(selector);
      for (const element of this.everythingBelow()) if (isWanted(element)) return element;
      return null;
    }
    closest(selector) {
      const isWanted = selectorOf(selector);
      for (let element = this; element; element = element.parentElement) if (isWanted(element)) return element;
      return null;
    }
    contains(node) {
      for (let above = node; above; above = above.parentNode) if (above === this) return true;
      return false;
    }
    get rows() {
      return this.querySelectorAll("tr");
    }
    get cells() {
      return this.children.filter(({ localName }) => localName === "td" || localName === "th");
    }
    insertRow(at = -1) {
      const row = new PageElement("tr"),
        { rows } = this;
      if (at < 0 || at >= rows.length) this.append(row);
      else rows[at].before(row);
      return row;
    }
    deleteRow(at) {
      this.rows.at(at).remove();
    }
    insertCell() {
      return this.appendChild(new PageElement("td"));
    }
    get options() {
      return this.querySelectorAll("option");
    }
    get selectedOptions() {
      const { options } = this,
        picked = options.findLast((option) => option.selected) ?? (this.#isNoOptionPicked ? null : options[0]);
      return picked ? [picked] : [];
    }
    get selectedIndex() {
      return this.options.indexOf(this.selectedOptions[0]);
    }
    get value() {
      if (this.localName === "select") return this.selectedOptions[0]?.value ?? "";
      if (this.localName === "option") return this.getAttribute("value") ?? this.textContent;
      return this.#typedValue ?? this.getAttribute("value") ?? "";
    }
    set value(value) {
      if (this.localName === "select") {
        const picked = this.options.find((option) => option.value === String(value));
        for (const option of this.options) option.selected = option === picked;
        this.#isNoOptionPicked = !picked;
      } else if (this.localName === "option") this.setAttribute("value", value);
      else this.#typedValue = String(value);
    }
    click() {
      if (this.disabled) return;
      const isFollowed = this.dispatchEvent(new events.MouseEvent("click", { bubbles: true, cancelable: true })),
        link = this.closest("a[href]");
      if (!isFollowed || !link) return;
      if (link.hasAttribute("download")) document.downloads.push({ name: link.download, href: link.href });
      else if (link.href.startsWith("#")) location.hash = link.href;
      else refuse("a link to " + link.href);
    }
    focus() {
      if (document.activeElement === this) return;
      document.activeElement.blur();
      document.activeElement = this;
      this.dispatchEvent(new events.Event("focus"));
    }
    blur() {
      if (document.activeElement !== this || this === document.body) return;
      document.activeElement = document.body;
      this.dispatchEvent(new events.Event("blur"));
    }
    scrollIntoView() {}
    setPointerCapture() {}
    releasePointerCapture() {}
    showModal() {
      this.open = true;
    }
    close() {
      if (!this.open) return;
      this.open = false;
      this.dispatchEvent(new events.Event("close"));
    }
    getBoundingClientRect() {
      const { width, height } = this.size;
      return standIn("rectangle", { left: 0, top: 0, x: 0, y: 0, width, height, right: width, bottom: height });
    }
    get clientWidth() {
      return this.size.width;
    }
    get clientHeight() {
      return this.size.height;
    }
    get offsetParent() {
      if (!this.isConnected) return null;
      for (let element = this; element; element = element.parentElement)
        if (element.hidden || element.style.display === "none") return null;
      return this.parentElement;
    }
    getContext(kind) {
      if (this.localName !== "canvas" || kind !== "2d") refuse("getContext(" + kind + ") of " + this.localName);
      return (this.#canvasContext ??= canvasContextOf(this));
    }
  }
  for (const [property, attribute] of Object.entries(ATTRIBUTES_AS_TEXT))
    Object.defineProperty(PageElement.prototype, property, {
      get() {
        return this.getAttribute(attribute) ?? "";
      },
      set(value) {
        this.setAttribute(attribute, value);
      },
    });
  for (const property of ATTRIBUTES_AS_YES_OR_NO)
    Object.defineProperty(PageElement.prototype, property, {
      get() {
        return this.hasAttribute(property);
      },
      set(isWanted) {
        this.toggleAttribute(property, !!isWanted);
      },
    });
  for (const type of ["blur", "cancel", "change", "click", "close", "dblclick", "input", "keydown", "keyup", "load", "error",
    "pointercancel", "pointerdown", "pointermove", "pointerup"])
    Object.defineProperty(PageElement.prototype, "on" + type, {
      get() {
        return this.handlerOf(type);
      },
      set(handler) {
        this.setHandlerOf(type, handler);
      },
    });

  function addStartTag(open, tag, attributes) {
    const element = new PageElement(tag);
    if (ENDS_THE_ONE_BEFORE_IT.has(element.localName) && open.at(-1).localName === element.localName) open.pop();
    for (const [, name, quoted, singleQuoted, bare] of attributes.matchAll(HTML_ATTRIBUTE))
      element.setAttribute(name, unescaped(quoted ?? singleQuoted ?? bare ?? ""));
    if (element.localName === "canvas")
      for (const side of ["width", "height"]) if (element.hasAttribute(side)) element[side] = Number(element.getAttribute(side));
    open.at(-1).append(element);
    if (!HAS_NO_END_TAG.has(element.localName) && !HOLDS_TEXT_ONLY.has(element.localName)) open.push(element);
    return element;
  }
  function parseInto(root, html) {
    const open = [root],
      piece = new RegExp(HTML_PIECE);
    for (let found = piece.exec(html); found; found = piece.exec(html)) {
      const [, endTag, startTag, attributes, text] = found;
      if (text) open.at(-1).append(unescaped(text));
      else if (endTag) {
        const at = open.findLastIndex(({ localName }) => localName === endTag.toLowerCase());
        if (at > 0) open.length = at;
      } else if (startTag) {
        const element = addStartTag(open, startTag, attributes);
        if (!HOLDS_TEXT_ONLY.has(element.localName)) continue;
        const end = "</" + element.localName + ">",
          endsAt = html.indexOf(end, piece.lastIndex);
        element.append(html.slice(piece.lastIndex, endsAt));
        piece.lastIndex = endsAt + end.length;
      }
    }
  }

  const document = new PageElement("#document");
  giveOwn(document, {
    visibilityState: "visible",
    activeElement: null,
    downloads: [],
    documentElement: null,
    head: null,
    body: null,
    createElement: (tag) => new PageElement(tag),
    createTextNode: (text) => new PageText(text),
    getElementById(id) {
      const found = [...(elementsByTheirId.get(String(id)) ?? [])].filter((element) => element.id === String(id) && element.isConnected);
      return found.length > 1 ? document.querySelector("#" + id) : (found[0] ?? null);
    },
    load(html) {
      parseInto(document, html);
      document.documentElement = document.querySelector("html");
      document.head = document.querySelector("head");
      document.body = document.activeElement = document.querySelector("body");
    },
  });
  return { window, document, PageElement, events };
}
