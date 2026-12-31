// SPDX-License-Identifier: GPL-2.0-or-later
import { spawn } from "node:child_process";
import { appendFileSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";

export const ROOT = resolve(import.meta.dirname, "..", "..");
export const WWW = join(ROOT, "quixote", "www");
const SERVER = join(ROOT, "sancho", "posix", "ftwebd_simulated");
const RECORD_BYTES = 16;
const PAGE_MS_AT = 8;
const SAYS_ITS_PORT = /^ftwebd: https?:\/\/.*:(\d+)\/$/m;

function createClock(file) {
  let pageMs = 0;
  const append = () => {
    const wallMsThenPageMs = Buffer.alloc(RECORD_BYTES);
    wallMsThenPageMs.writeBigUInt64LE(BigInt(Date.now()));
    wallMsThenPageMs.writeBigUInt64LE(BigInt(pageMs), PAGE_MS_AT);
    appendFileSync(file, wallMsThenPageMs);
  };
  append();
  return {
    advance(ms) {
      pageMs += ms;
      append();
    },
  };
}

const portOnceItListens = (server) =>
  new Promise((listens, fails) => {
    let said = "";
    const hear = (bytes) => {
      said += bytes;
      const found = SAYS_ITS_PORT.exec(said);
      if (found) listens(Number(found[1]));
    };
    server.stdout.on("data", hear);
    server.stderr.on("data", hear);
    server.on("error", fails);
    server.on("exit", (code) => fails(new Error("the scan server ended with " + code + ": " + said)));
  });

export async function startServer({ env = {}, args = [], image = "" } = {}) {
  const folder = mkdtempSync(join(tmpdir(), "quixote-check-")),
    commandLog = join(folder, "commands.log"),
    clockFile = join(folder, "clock");
  writeFileSync(commandLog, "");
  const clock = createClock(clockFile),
    server = spawn(SERVER, ["--port", "0", "--www", WWW, "--session-alive-ms", "30000", ...args], {
      cwd: folder,
      stdio: ["ignore", "pipe", "pipe"],
      env: { ...process.env, FTIO_FAKE_DEVS: "micro-scan", FTIO_FAKE_LOG: commandLog, FTIO_FAKE_IMAGE: image,
        FTWEBD_SIMULATED_PAGE_CLOCK: clockFile, ...env },
    }),
    isGone = new Promise((gone) => server.once("close", gone)),
    stop = async () => {
      server.kill("SIGKILL");
      await isGone;
      rmSync(folder, { recursive: true, force: true });
    };
  try {
    const port = await portOnceItListens(server);
    return { base: "http://127.0.0.1:" + port, port, pid: server.pid, clock, stop, commands: () => readFileSync(commandLog, "utf8") };
  } catch (error) {
    await stop();
    throw error;
  }
}
