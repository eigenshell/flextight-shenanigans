// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { FOLDER, FRAMES, RECORD } from "../film.mjs";
import { addSecondScan, confirmFrame, everythingIsWritten, frameInTheRecord, hold, openReview, theReviewIsAtRest } from "../review.mjs";

const SECOND = "2026-12-02_001";
const REVIEW = "#s=" + FOLDER;
const WHY = "scanning: stop it or wait until it is done";
const WAYS_OUT = ["#", "#lib", "#settings", "#", "#settings"];
const EVERY_FRAME = Array.from({ length: FRAMES }, (_, index) => index + 1);
const RECORDS_OF_HALF_A_WINDOW = 150;
const LONGEST_PAUSE_BEFORE_A_SECOND_TRY_MS = 2000;
const QUEUE_WITHIN_MS = 15000;

const waysOut = (page) => [...page.run('document.querySelectorAll("nav a, header a")')].filter((link) => !link.textContent.includes("Review"));
const isLocked = (page) => waysOut(page).every((link) => !link.hasAttribute("href") && link.title === WHY && link.classList.contains("greyed"));
const isFree = (page) => waysOut(page).every((link) => link.hasAttribute("href") && !link.title && !link.classList.contains("greyed"));
const libraryIsShown = (page) => page.until(() => page.location.hash.startsWith("#lib") && !page.$("lib").hidden && page.$("vw-say"), "the Library");
const framesPosted = (page) => page.posted.flatMap(({ frames }) => frames);
const dngsClosed = (disk) => disk.log.filter((line) => line.startsWith("close scans/" + FOLDER + "/raw/"));
async function freeAndTheLibraryOpens(page) {
  await page.until(() => isFree(page), "the ways out are free", QUEUE_WITHIN_MS);
  assert.deepEqual(waysOut(page).map((link) => link.getAttribute("href")), WAYS_OUT);
  waysOut(page)[1].click();
  await libraryIsShown(page);
}
async function everyFrameIsSavedOnce(page) {
  const { disk } = page;
  await page.until(() => EVERY_FRAME.every((n) => frameInTheRecord(disk, n).raw), "every frame saved", QUEUE_WITHIN_MS);
  await page.until("!writersByWindowTask.size", "no frame is being written");
  await everythingIsWritten(page);
  assert.deepEqual([framesPosted(page).length, dngsClosed(disk).length], [FRAMES, FRAMES]);
}
async function savedAndFree(page) {
  assert.equal(page.location.hash, REVIEW);
  await page.until(() => EVERY_FRAME.every((n) => frameInTheRecord(page.disk, n).raw), "every frame saved", QUEUE_WITHIN_MS);
  await freeAndTheLibraryOpens(page);
}
async function lockedHalfway(t, numbers = EVERY_FRAME) {
  const film = await t.landed(),
    { held, letGo } = hold();
  let received = 0;
  addSecondScan(film.disk, SECOND);
  const page = await openReview(t, { film, onSocket: () => ({ message: (event, goOn) => void (++received > RECORDS_OF_HALF_A_WINDOW ? held.then(goOn) : goOn()) }) });
  assert.ok(isFree(page));
  for (const n of numbers) await confirmFrame(page, n);
  await page.until(() => framesPosted(page).length === numbers.length && received > RECORDS_OF_HALF_A_WINDOW, "every frame queued and half a window");
  assert.ok(isLocked(page));
  return { ...film, page, letGo };
}

export const checks = {
  async staysuntildone(t) {
    const { page, letGo } = await lockedHalfway(t),
      opened = page.run("openScan"),
      isSentBack = async (leave, how) => {
        const before = page.saids.length;
        leave();
        await page.until(() => page.location.hash === REVIEW && page.saids.slice(before).includes(WHY), "sent back from " + how);
        await page.noMoreWork();
      };
    assert.ok(page.$("add").disabled && page.$("add").title);
    for (const link of waysOut(page)) {
      link.click();
      assert.equal(page.location.hash, REVIEW);
    }
    for (const address of ["lib", "settings", "lib=" + SECOND, "s=" + SECOND, ""]) {
      await isSentBack(() => page.go(address), "#" + address);
      assert.ok(page.location.hash === REVIEW && page.$("lib").hidden && page.$("settings").hidden && page.$("landing").hidden);
    }
    for (const time of ["first", "second"]) await isSentBack(() => page.run("history.back()"), time + " Back");
    assert.ok(page.run("openScan") === opened, "the review was opened again");
    letGo();
    await everyFrameIsSavedOnce(page);
    await page.until(() => isFree(page), "the ways out are free", QUEUE_WITHIN_MS);
    page.run("history.back()");
    await page.until(() => !page.location.hash && !page.$("landing").hidden, "Back reaches the start");
    await freeAndTheLibraryOpens(page);
  },

  async stopfreesthepage(t) {
    const { page, letGo } = await lockedHalfway(t);
    assert.ok(!page.$("clr").hidden && !page.$("clr").disabled && !page.$("stop").disabled);
    page.$("clr").click();
    await page.until("!lastQ.tasks.some(({ state }) => state === 'queued')", "the queue cleared");
    page.$("stop").click();
    await page.until("lastQ.tasks.every(({ state }) => ended(state))", "every scan task ended");
    letGo();
    await freeAndTheLibraryOpens(page);
    await everythingIsWritten(page);
    assert.ok(!EVERY_FRAME.some((n) => frameInTheRecord(page.disk, n).raw), "a frame is saved after Stop");
    assert.ok(!page.run("lastQ.tasks.some(({ kind, state }) => kind === 'scan' && state === 'done')"), "a scan went on after Stop");
  },

  async stopthatneverends(t) {
    const { page } = await lockedHalfway(t, [1]);
    page.onFetch = (path, { method }) => method === "DELETE" ? new Response('{"was":"running"}') : null;
    page.$("stop").click();
    await freeAndTheLibraryOpens(page);
    assert.equal(page.run("lastQ.tasks.at(-1).state"), "running");
  },

  async openedsomewhereelse(t) {
    const { page } = await lockedHalfway(t),
      reloaded = await page.reload({ hash: "#lib", onSocket: null });
    await theReviewIsAtRest(reloaded);
    await savedAndFree(reloaded);
  },

  async heardonlylater(t) {
    const { page } = await lockedHalfway(t);
    let isStreamUp = false;
    const reloaded = await page.reload({ hash: "#lib", onSocket: null, onEvents: () => isStreamUp });
    await freeAndTheLibraryOpens(reloaded);
    isStreamUp = true;
    reloaded.advance(LONGEST_PAUSE_BEFORE_A_SECOND_TRY_MS);
    await theReviewIsAtRest(reloaded);
    await savedAndFree(reloaded);
  },

  async reviewthatcannotopen(t) {
    t.expectError(/no focus/);
    const { page, disk } = await lockedHalfway(t, [1]),
      leavesAfterReload = async (isNotOpen, goOn = () => {}) => {
        const reloaded = await page.reload({ hash: REVIEW });
        await reloaded.until(isNotOpen + " && lastQ.tasks.some((task) => task.state === 'running')", "a review that does not open");
        await freeAndTheLibraryOpens(reloaded);
        await reloaded.noMoreWork();
        assert.ok(isFree(reloaded) && reloaded.location.hash === "#lib");
        await goOn(reloaded);
        reloaded.close();
      },
      record = disk.text(RECORD);
    disk.put(RECORD, "{");
    await leavesAfterReload('$("rst") && $("rst").textContent.includes("not opened")', async (reloaded) => {
      reloaded.go("s=" + SECOND);
      await theReviewIsAtRest(reloaded, SECOND + ".preview1");
      await reloaded.run("onQueue(lastQ)");
      await reloaded.noMoreWork();
      assert.ok(isFree(reloaded) && reloaded.location.hash === "#s=" + SECOND, "sent away from a scan that opens");
    });
    disk.put(RECORD, record);
    page.onOp = (op, args, answer) => op === "focusStripLoad" && (answer({ err: "no focus" }), true);
    await leavesAfterReload("openScan && folderOfTheReviewNotOpened");
    page.onOp = null;
    disk.permission = "prompt";
    await leavesAfterReload('$("alw") && !$("alw").hidden', async (reloaded) => {
      reloaded.run('lib.permission = "granted"; addButtonShow()');
      assert.ok(isLocked(reloaded), "free although the folder was allowed elsewhere");
    });
  },

  async neverlockedforgood(t) {
    const { page, server } = await lockedHalfway(t, [1]),
      isFreeWith = (changed, before) => {
        page.run(changed + "; addButtonShow()");
        const isFreeNow = isFree(page);
        page.run(before + "; addButtonShow()");
        return isFreeNow && isLocked(page);
      };
    assert.ok(isFreeWith("lastQ.is_park_failed = true", "lastQ.is_park_failed = false"), "the scanner could not park");
    assert.ok(isFreeWith('heldToken = sessionToken; sessionToken = ""', "sessionToken = heldToken"), "control lost");
    await server.stop();
    await page.until(() => isFree(page), "free without the scan server");
    assert.equal(page.run("lastQ.tasks.at(-1).state"), "running");
  },

  async previewlocks(t) {
    const { held, letGo } = hold(),
      end = hold(),
      page = await openReview(t, { onSocket: () => ({ message: (event, goOn) => void held.then(goOn) }) });
    page.onOp = (op) => (op === "streamEnd" ? end.held : null);
    await page.run('redo(cur, "strip")');
    await page.run('post("/api/tasks", { strip: cur, kind: "preview", name: "strip", then: "wait", holder: holderOf() })');
    await page.until(() => isLocked(page), "locked by the preview");
    letGo();
    await page.until("[...calls.values()].length === 1 && lastQ.tasks.at(-1).state === 'done'", "the preview done and not yet taken in");
    assert.ok(isLocked(page), "free before the preview is taken in");
    end.letGo();
    await freeAndTheLibraryOpens(page);
  },

  async lockedwhilesending(t) {
    const { held, letGo } = hold();
    let isSending = false;
    const page = await openReview(t, { onFetch(path, { method = "GET" }, goOn) {
      if (path !== "/api/tasks" || method !== "POST") return null;
      isSending = true;
      return held.then(goOn);
    } });
    await confirmFrame(page, 1);
    await page.until(() => isSending, "the scan is being sent");
    assert.ok(isLocked(page));
    page.run("heldStream = eventStream; eventStream = null; addButtonShow()");
    assert.ok(isFree(page), "locked without the scan server");
    page.run("eventStream = heldStream; addButtonShow()");
    letGo();
    await page.until(() => frameInTheRecord(page.disk, 1).raw, "the frame saved", QUEUE_WITHIN_MS);
    await freeAndTheLibraryOpens(page);
  },

  async watchingtabisfree(t) {
    const { page, disk, server, letGo } = await lockedHalfway(t),
      token = page.run("sessionToken");
    disk.session = {};
    const watching = await t.page({ server, disk, hash: "#lib" });
    await libraryIsShown(watching);
    await watching.until("lastQ.tasks.some((t) => t.state === 'running')", "the watching tab hears the queue");
    assert.ok(!watching.run("sessionToken") && isFree(watching));
    watching.go("lib=" + FOLDER);
    await watching.until('vw.folderShown && $("vw-scans").textContent.includes("' + FOLDER + '")', "the scan in the watching tab's Library");
    assert.ok(isLocked(page) && page.run("sessionToken") === token);
    letGo();
    await everyFrameIsSavedOnce(page);
    watching.$("vw-again").click();
    await watching.until(`document.querySelectorAll("#lib figure").length === ${FRAMES}`, "every frame in the watching tab's Library");
    assert.ok(isFree(watching) && page.run("sessionToken") === token);
    await freeAndTheLibraryOpens(page);
  },
};
