// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
{
  const MODEL_NAMES = ["dust.bin", "orient.bin"];
  const AS_BASE64_TEXT = ".txt";
  const fetch_from_the_page = window.fetch.bind(window);
  const decode_base64_to_bytes = (text) => {
    const binary = atob(text.replace(/\s+/g, ""));
    const bytes = new Uint8Array(binary.length);
    for (let i = 0; i < binary.length; i++) bytes[i] = binary.charCodeAt(i);
    return bytes;
  };
  window.fetch = async (resource, options) => {
    if (!MODEL_NAMES.includes(resource)) return fetch_from_the_page(resource, options);
    const answer = await fetch_from_the_page(resource + AS_BASE64_TEXT, options);
    if (!answer.ok) return answer;
    const bytes = decode_base64_to_bytes(await answer.text());
    return new Response(bytes, { status: 200, headers: { "Content-Type": "application/octet-stream" } });
  };
}
