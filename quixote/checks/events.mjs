// SPDX-License-Identifier: GPL-2.0-or-later
const NO_KEY_HELD = { ctrlKey: false, shiftKey: false, altKey: false, metaKey: false };
const POINTER_AT_REST = { ...NO_KEY_HELD, clientX: 0, clientY: 0, button: 0, buttons: 0, detail: 0, pointerId: 1, pointerType: "mouse" };
const LISTENER_OPTIONS = new Set(["once", "passive"]);

export function createEvents({ refuse, standInClass }) {
  class PageEvent extends standInClass("event") {
    target = null;
    currentTarget = null;
    defaultPrevented = false;
    isStopped = false;
    isStoppedAtOnce = false;
    constructor(type, { bubbles = false, cancelable = false, ...fields } = {}) {
      super();
      Object.defineProperties(this, Object.getOwnPropertyDescriptors({ type, bubbles, cancelable, ...fields }));
    }
    preventDefault() {
      if (this.cancelable) this.defaultPrevented = true;
    }
    stopPropagation() {
      this.isStopped = true;
    }
    stopImmediatePropagation() {
      this.isStopped = this.isStoppedAtOnce = true;
    }
  }
  const eventWith = (defaults) =>
    class extends PageEvent {
      constructor(type, fields) {
        super(type, { ...defaults, ...fields });
      }
    };
  class PageEventTarget extends standInClass("element") {
    #listeners = new Map();
    addEventListener(type, listener, options = {}) {
      for (const name of Object.keys(options))
        if (!LISTENER_OPTIONS.has(name)) refuse("addEventListener option " + name);
      if (!this.#listeners.has(type)) this.#listeners.set(type, []);
      const listeners = this.#listeners.get(type);
      if (!listeners.some((known) => known.listener === listener)) listeners.push({ listener, isOnce: !!options.once });
    }
    removeEventListener(type, listener) {
      const listeners = this.#listeners.get(type) ?? [];
      this.#listeners.set(type, listeners.filter((known) => known.listener !== listener));
    }
    parentOfEvents() {
      return null;
    }
    handlerOf() {
      return null;
    }
    hear(event) {
      event.currentTarget = this;
      const handler = this.handlerOf(event.type);
      if (handler && handler.call(this, event) === false) event.preventDefault();
      for (const { listener, isOnce } of [...(this.#listeners.get(event.type) ?? [])]) {
        if (event.isStoppedAtOnce) return;
        if (isOnce) this.removeEventListener(event.type, listener);
        listener.call(this, event);
      }
    }
    dispatchEvent(event) {
      event.target = this;
      for (let hearing = this; hearing; hearing = event.bubbles ? hearing.parentOfEvents() : null) {
        hearing.hear(event);
        if (event.isStopped) break;
      }
      return !event.defaultPrevented;
    }
  }
  const PointerEvent = eventWith(POINTER_AT_REST);
  return {
    PageEventTarget,
    Event: PageEvent,
    CustomEvent: eventWith({ detail: null }),
    KeyboardEvent: eventWith({ ...NO_KEY_HELD, key: "", code: "", repeat: false, isComposing: false }),
    MouseEvent: PointerEvent,
    PointerEvent,
  };
}
