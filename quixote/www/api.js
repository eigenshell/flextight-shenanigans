// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

async function fetchSayingWhyNot(path, options) {
  try {
    return await fetch(path, options);
  } catch (e) {
    scanLogRequestFailed(options.method || "GET", path, 0, (e && e.message) || String(e));
    throw e;
  }
}
async function api(path, options) {
  const asked = Object.assign({}, options),
    failed = (status, why) => scanLogRequestFailed(asked.method || "GET", path, status, why);
  asked.headers = H(asked.headers);
  let response, text;
  try {
    response = await fetch(path, asked);
    text = await response.text();
  } catch (e) {
    failed(0, (e && e.message) || String(e));
    throw e;
  }
  let answer;
  try {
    answer = JSON.parse(text);
  } catch {
    answer = null;
  }
  if (response.ok) return answer;
  const why = answer && answer.error ? answer.error : response.status + " " + response.statusText;
  failed(response.status, why);
  throw new Error(why);
}
const post = (path, body) =>
  api(path, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) });
