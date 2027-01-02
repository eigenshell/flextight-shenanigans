// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { until } from "../page.mjs";

const MICROCODE_BYTES = 65536;
const SYNTHETIC_ON_THE_SIMULATED_SERVERS_LIST = Uint8Array.from({ length: MICROCODE_BYTES }, (_, i) => (i * 7 + 3) ^ (i >> 8));
const RESTART_COMMAND = / 10 3b010000000000000a00 00f000fff00000000000$/m;

async function onceUploadAndScannerAgree(path, { method = "GET" }, goOn) {
  if (path !== "/setup/microcode" || method !== "GET") return null;
  return until(async () => {
    const answer = await goOn(),
      { state, scanner } = await answer.clone().json();
    return (state !== "idle" || scanner !== "loader") && answer;
  }, "an upload that ended and a scanner that runs its microcode");
}
async function openSetup(t, { isStored = true, env = {} } = {}) {
  const folder = mkdtempSync(join(tmpdir(), "microcode-")),
    file = join(folder, "synthetic");
  writeFileSync(file, SYNTHETIC_ON_THE_SIMULATED_SERVERS_LIST);
  try {
    const server = await t.server({ args: isStored ? ["--microcode", file] : [], env }),
      page = await t.page({ server, hash: "#settings", onFetch: onceUploadAndScannerAgree });
    await page.until(() => page.text("mc-ver") !== "…" && !page.$("mc-replace").disabled, "the microcode's state in Setup");
    return { server, page };
  } finally {
    rmSync(folder, { recursive: true });
  }
}
async function pressSend({ server, page }) {
  await page.until(() => !page.$("mc-send").disabled, "a scanner that runs its microcode");
  page.$("mc-send").click();
  assert.equal(page.$("mc-send").disabled, true);
  await page.until(() => !page.$("mc-replace").disabled, "the end of the send");
  assert.match(page.asked.at(-1), /not been tried on a real scanner/);
  assert.match(server.commands(), RESTART_COMMAND);
}

export const checks = {
  async storedmicrocodesent(t) {
    const setup = await openSetup(t);
    await pressSend(setup);
    assert.equal(setup.page.text("mc-rsay"), "the scanner runs the stored microcode: synthetic (tests only)");
  },
  async restartwithoutanswer(t) {
    const setup = await openSetup(t, { env: { FTIO_FAKE_RESTART: "no-answer" } });
    await pressSend(setup);
    assert.match(setup.page.text("mc-rsay"), /switch it off, wait 10 s and switch it on/);
    assert.equal(setup.page.$("mc-send").disabled, true);
  },
  async restartignored(t) {
    const setup = await openSetup(t, { env: { FTIO_FAKE_RESTART: "ignored" } });
    await pressSend(setup);
    assert.match(setup.page.text("mc-rsay"), /^not sent: the scanner kept running its microcode/);
  },
  async nothingstoredtosend(t) {
    const { page } = await openSetup(t, { isStored: false });
    assert.equal(page.$("mc-send").disabled, true);
    assert.match(page.text("mc-send-why"), /^No microcode is stored/);
  },
};
