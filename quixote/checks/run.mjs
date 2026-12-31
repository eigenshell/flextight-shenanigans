// SPDX-License-Identifier: GPL-2.0-or-later
import { fork } from "node:child_process";
import { mkdtempSync, readdirSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { pathToFileURL } from "node:url";
import { filmStrip, landed } from "./film.mjs";
import { openPage, placesTheMistakeFits, sleep, whenTheMistakeIsLoaded } from "./page.mjs";
import { startServer } from "./server.mjs";

const CHECKS_DIR = resolve(process.env.CHECKS_DIR || join(import.meta.dirname, "groups"));
const CHECK_LIMIT_MS = Number(process.env.CHECK_LIMIT_MS || 20000);
const START_LIMIT_MS = 20000;
const LATE_ERRORS_WAITED_FOR_MS = 30;
const LAST_LATE_ERRORS_WAITED_FOR_MS = 300;
const GROUPS_AT_ONCE = 2;
const NODE_OPTIONS_OF_A_GROUP = ["--max-old-space-size=1024", "--experimental-eventsource", "--no-warnings"];
const RUNS_ONE_GROUP = "--group";
const STACK_LINES_SHOWN = 12;
const CLOCK_TICKS_PER_SECOND = 100;
const CHILDREN_USER_TICKS_AT = 13;
const EXIT_RED = 1;
const EXIT_MISTAKE_DOES_NOT_FIT = 2;
const EXIT_INTERRUPTED = 130;

const checksOf = async (file) => (await import(pathToFileURL(join(CHECKS_DIR, file)))).checks;
const stackOf = (error) => String(error?.stack ?? error).split("\n").slice(0, STACK_LINES_SHOWN).join("\n");
const nextTurn = () => new Promise(setImmediate);

const errorsOfNoPage = [];
const errorsByPage = [];
let expectedByTheLastCheck = [];
const takeErrorsNotIn = (expected) =>
  [...new Set([...errorsByPage, errorsOfNoPage].flatMap((errors) => errors.splice(0)))]
    .filter((error) => !expected.some((pattern) => pattern.test(error)));
async function runCheck(check) {
  const toEnd = new Set(),
    expected = [];
  const endedAfterwards = (server) => {
    toEnd.add(() => server.stop());
    return server;
  };
  const closedAfterwards = (page) => {
    const close = () => page.close();
    errorsByPage.push(page.errors);
    toEnd.add(close);
    page.whenClosed.then(() => toEnd.delete(close));
  };
  const t = {
    page: (options) => openPage({ ...options, onOpen: closedAfterwards }),
    server: async (options = {}) => endedAfterwards(await startServer({ ...options, image: options.image ?? (await filmStrip()) })),
    async landed(options) {
      const film = await landed(options);
      endedAfterwards(film.server);
      return film;
    },
    expectError: (pattern) => void expected.push(pattern),
  };
  const errors = [];
  try {
    await check(t);
  } catch (error) {
    errors.push(stackOf(error));
  }
  await nextTurn();
  for (const end of [...toEnd].reverse()) await end();
  await nextTurn();
  const unexpected = takeErrorsNotIn(expected);
  expectedByTheLastCheck = expected;
  return [...errors, ...unexpected.map((error) => "an error the check did not expect: " + error)].join("\n") || null;
}
async function answerWithTheChecksOf(file) {
  for (const event of ["unhandledRejection", "uncaughtException"]) process.on(event, (error) => errorsOfNoPage.push(stackOf(error)));
  process.on("disconnect", () => process.kill(-process.pid, "SIGKILL"));
  whenTheMistakeIsLoaded(() => process.send({ isMistakeLoaded: true }));
  const checks = await checksOf(file);
  const answerTo = {
    run: async (name) => ({ name, error: await runCheck(checks[name]) }),
    lateErrors: async (ms) => {
      await sleep(ms);
      return { lateErrors: takeErrorsNotIn(expectedByTheLastCheck) };
    },
  };
  process.on("message", async ({ call, about }) => process.send(await answerTo[call](about)));
  process.send({ isReady: true });
}

const processesUnderWay = new Set();
let isMistakeLoaded = false;
function startGroupProcess(file) {
  const child = fork(import.meta.filename, [RUNS_ONE_GROUP, file], { execArgv: NODE_OPTIONS_OF_A_GROUP, detached: true }),
    waiting = [];
  const settle = (answer) => waiting.splice(0).forEach((answered) => answered(answer));
  child.on("message", (answer) => {
    if (answer.isMistakeLoaded) isMistakeLoaded = true;
    else settle(answer);
  });
  child.on("exit", (code, signal) => settle({ error: "its process ended with " + (signal ?? code) }));
  const group = {
    answerWithin: (ms) =>
      new Promise((answered) => {
        const timer = setTimeout(settle, ms, { error: "still running after " + ms + " ms" });
        waiting.push((answer) => (clearTimeout(timer), answered(answer)));
      }),
    ask(call, about) {
      const answer = group.answerWithin(CHECK_LIMIT_MS);
      if (child.connected) child.send({ call, about });
      return answer;
    },
    async end() {
      const isGone = child.exitCode !== null || child.signalCode !== null ? null : new Promise((gone) => child.once("exit", gone));
      group.kill();
      await isGone;
      processesUnderWay.delete(group);
    },
    kill() {
      try {
        process.kill(-child.pid, "SIGKILL");
      } catch (error) {
        if (error.code !== "ESRCH") throw error;
      }
    },
  };
  processesUnderWay.add(group);
  return group;
}

async function runGroup({ file, names }, say) {
  const left = [...names];
  while (left.length) {
    const group = startGroupProcess(file),
      started = await group.answerWithin(START_LIMIT_MS);
    let isUsable = !!started.isReady;
    if (!isUsable) for (const name of left.splice(0)) say(name, 0, started.error);
    while (isUsable && left.length) {
      const name = left.shift(),
        startedAt = performance.now(),
        answer = await group.ask("run", name),
        ms = performance.now() - startedAt;
      isUsable = answer.name === name;
      const { lateErrors = [], error } = isUsable ? await group.ask("lateErrors", left.length ? LATE_ERRORS_WAITED_FOR_MS : LAST_LATE_ERRORS_WAITED_FOR_MS) : {},
        errors = [answer.error, error, ...lateErrors.map((late) => "an error after the check's end: " + late)].filter(Boolean);
      isUsable &&= !error;
      say(name, ms, errors.join("\n"));
    }
    await group.end();
  }
}

function cpuSecondsOfEverythingStarted() {
  const stat = readFileSync("/proc/self/stat", "utf8"),
    afterTheName = stat.slice(stat.lastIndexOf(")") + 2).split(" "),
    [user, system] = afterTheName.slice(CHILDREN_USER_TICKS_AT).map(Number),
    own = process.cpuUsage();
  return (user + system) / CLOCK_TICKS_PER_SECOND + (own.user + own.system) / 1e6;
}

async function groupsWith(wanted) {
  const groups = [],
    groupOf = new Map();
  for (const file of readdirSync(CHECKS_DIR).filter((name) => name.endsWith(".mjs")).sort()) {
    const names = Object.keys((await checksOf(file)) ?? {});
    if (!names.length) throw new Error("no checks in " + file);
    for (const name of names) {
      if (groupOf.has(name)) throw new Error("two checks are called " + name + ": in " + groupOf.get(name) + " and " + file);
      groupOf.set(name, file);
    }
    const chosen = names.filter((name) => !wanted.length || wanted.includes(name));
    if (chosen.length) groups.push({ file, names: chosen });
  }
  const unknown = wanted.filter((name) => !groupOf.has(name));
  if (unknown.length) throw new Error("no such check: " + unknown.join(", "));
  return groups;
}

function endWhenInterrupted(removeOwnFolder) {
  for (const signal of ["SIGINT", "SIGTERM", "SIGHUP"])
    process.on(signal, () => {
      for (const group of processesUnderWay) group.kill();
      removeOwnFolder();
      process.exit(EXIT_INTERRUPTED);
    });
}

async function runEverything(wanted) {
  const places = placesTheMistakeFits();
  if (places !== 1) {
    console.error("the mistake fits " + places + " places, not one");
    return EXIT_MISTAKE_DOES_NOT_FIT;
  }
  const groups = await groupsWith(wanted),
    ownFolder = mkdtempSync(join(tmpdir(), "quixote-checks-")),
    removeOwnFolder = () => rmSync(ownFolder, { recursive: true, force: true });
  process.env.TMPDIR = ownFolder;
  endWhenInterrupted(removeOwnFolder);
  let ran = 0,
    red = 0;
  const say = (name, ms, error) => {
    ran++;
    if (error) red++;
    console.log((error ? "RED  " : "ok   ") + name + "  " + Math.round(ms) + " ms" + (error ? "\n     " + error.replaceAll("\n", "\n     ") : ""));
  };
  const runTheRest = async () => {
    while (groups.length) await runGroup(groups.shift(), say);
  };
  await Promise.all(Array.from({ length: GROUPS_AT_ONCE }, runTheRest));
  removeOwnFolder();
  console.log(ran + " checks, " + red + " red, " + Math.round(cpuSecondsOfEverythingStarted()) + " CPU s");
  if (process.env.MISTAKE && !isMistakeLoaded) {
    console.error("no page loaded the file with the mistake");
    return EXIT_MISTAKE_DOES_NOT_FIT;
  }
  return ran && !red ? 0 : EXIT_RED;
}

if (process.argv[2] === RUNS_ONE_GROUP) await answerWithTheChecksOf(process.argv[3]);
else process.exit(await runEverything(process.argv.slice(2)));
