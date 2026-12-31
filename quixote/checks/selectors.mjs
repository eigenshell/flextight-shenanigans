// SPDX-License-Identifier: GPL-2.0-or-later
const ONE_CONDITION = /^(?:([a-z][\w-]*)|#([\w-]+)|\.([\w-]+)|\[([\w-]+)(?:(\^?=)"([^"\]]*)")?\])/i;

const conditionOf = ([, tag, id, className, attribute, comparison, wanted]) => {
  if (tag) return (element) => element.localName === tag.toLowerCase();
  if (id) return (element) => element.id === id;
  if (className) return (element) => element.classList.contains(className);
  if (!comparison) return (element) => element.hasAttribute(attribute);
  if (comparison === "=") return (element) => element.getAttribute(attribute) === wanted;
  return (element) => (element.getAttribute(attribute) ?? "").startsWith(wanted);
};

export function createSelectors(refuse) {
  const read = new Map();
  const conditionsOf = (compound, selector) => {
    const conditions = [];
    for (let rest = compound; rest; ) {
      const found = ONE_CONDITION.exec(rest);
      if (!found) refuse("the selector " + selector);
      conditions.push(conditionOf(found));
      rest = rest.slice(found[0].length);
    }
    return conditions;
  };
  const readSelector = (selector) =>
    selector.split(",").map((one) => {
      if (!one.trim()) refuse("the selector " + JSON.stringify(selector));
      return one.trim().split(/\s+/).map((compound) => conditionsOf(compound, selector));
    });
  const isMatch = (element, compounds, last) => {
    if (!compounds[last].every((isTrueFor) => isTrueFor(element))) return false;
    if (last === 0) return true;
    for (let above = element.parentElement; above; above = above.parentElement)
      if (isMatch(above, compounds, last - 1)) return true;
    return false;
  };
  return (selector) => {
    if (!read.has(selector)) read.set(selector, readSelector(selector));
    const alternatives = read.get(selector);
    return (element) => alternatives.some((compounds) => isMatch(element, compounds, compounds.length - 1));
  };
}
