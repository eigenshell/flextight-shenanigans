// SPDX-License-Identifier: GPL-2.0-or-later
const READ_BY_JAVASCRIPT_ITSELF = new Set(["then", "toJSON"]);
export const neverAnswered = () => new Promise(() => {});

export function createStandIns(report) {
  const refuse = (call) => {
    const error = new Error("not in the stand-in for the browser: " + call);
    report(error.message);
    throw error;
  };
  const isLeftToJavaScript = (target, name) =>
    typeof name === "symbol" || name in target || READ_BY_JAVASCRIPT_ITSELF.has(name);
  const refusingUnknownMembersOf = (what, base = Object.prototype) =>
    new Proxy(Object.create(base), {
      get: (target, name, receiver) =>
        isLeftToJavaScript(target, name) ? Reflect.get(target, name, receiver) : refuse(what + "." + name),
      set: (target, name, value, receiver) =>
        isLeftToJavaScript(target, name) ? Reflect.set(target, name, value, receiver) : refuse(what + "." + name + " = …"),
      has: (target, name) => isLeftToJavaScript(target, name) || refuse(JSON.stringify(name) + " in " + what),
    });
  const standIn = (what, members) => Object.setPrototypeOf(members, refusingUnknownMembersOf(what));
  const standInClass = (what) => {
    function StandIn() {}
    StandIn.prototype = refusingUnknownMembersOf(what);
    return StandIn;
  };
  const closedToOthers = (what, object) =>
    new Proxy(object, {
      get: (target, name) => (isLeftToJavaScript(target, name) ? Reflect.get(target, name) : refuse(what + "." + name)),
    });
  return { refuse, closedToOthers, refusingUnknownMembersOf, standIn, standInClass };
}
