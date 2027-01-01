// SPDX-License-Identifier: GPL-2.0-or-later
import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import { FOLDER, RECORD, SPOOLS } from "../film.mjs";
import { until } from "../page.mjs";
import { addSecondScan, confirmFrame, everythingIsWritten, frameInTheRecord, frameIsSaved, hold, NOTE_OF_FRAME_ONE, openReview, pressRescan,
  theReviewIsAtRest } from "../review.mjs";

const RAW = "scans/" + FOLDER + "/raw/";
const SECOND = "2026-12-02_001";
const SECOND_ID = SECOND + ".preview1";
const END_RECORD = 5;

const dngsOnDisk = (disk) => disk.ls(RAW).filter((path) => path.endsWith(".dng"));
const isARescansDngClosed = (disk) => disk.log.some((line) => /^close .*_01_\d+\.dng$/.test(line));
const copyOfTheWindow = (disk) => disk.ls(SPOOLS).find((path) => path.startsWith(SPOOLS + "w01_"));
const areCopyAndNoteKept = (disk) => !!copyOfTheWindow(disk) && !!disk.local[NOTE_OF_FRAME_ONE];
const changeTheNote = (disk, changes) =>
  (disk.local[NOTE_OF_FRAME_ONE] = JSON.stringify({ ...JSON.parse(disk.local[NOTE_OF_FRAME_ONE]), ...changes }));
function assertTheDngIsWhole(disk, { file, sha256 }) {
  assert.equal(createHash("sha256").update(disk.bytes("scans/" + FOLDER + "/" + file)).digest("hex"), sha256);
}
async function assertTheRescanIsSaved(page, first) {
  const { disk } = page;
  await page.until(() => !copyOfTheWindow(disk) && !disk.local[NOTE_OF_FRAME_ONE], "the copy and the note are gone");
  await everythingIsWritten(page);
  const { raw } = frameInTheRecord(disk, 1);
  assert.notEqual(raw.task, first.task);
  assertTheDngIsWhole(disk, raw);
  assert.deepEqual(dngsOnDisk(disk).sort(), [RAW + raw.file.slice("raw/".length), RAW + "preview1.dng"].sort());
}
async function frameOneSaved(t) {
  const film = await t.landed(),
    page = await openReview(t, { film });
  await confirmFrame(page, 1);
  await frameIsSaved(page, 1);
  await everythingIsWritten(page);
  return { ...film, page, first: frameInTheRecord(film.disk, 1).raw };
}
async function rescanWhoseRecordIsHeld({ page, disk }) {
  const { held, letGo } = hold();
  disk.before = (what, path) => (what === "open" && path === RECORD && isARescansDngClosed(disk) ? held : null);
  pressRescan(page);
  await page.until(() => isARescansDngClosed(disk) && page.run('lastQ.tasks.at(-1).state === "done"'), "the rescan's DNG closed");
  await page.noMoreWork();
  assert.ok(areCopyAndNoteKept(disk), "gone before the record names the DNG");
  return letGo;
}
async function leftToWork(page) {
  await page.noMoreWork();
  await page.until("!writersByWindowTask.size", "no frame is being written");
  await everythingIsWritten(page);
}

export const checks = {
  async reloadmidrescan(t) {
    const film = await frameOneSaved(t),
      { page, disk, server, first } = film,
      older = disk.bytes(RAW + "1_01.dng");
    let acknowledgedBytes = 0,
      isEndReceived = false;
    page.onSocket = () => ({
      message(event, goOn) {
        isEndReceived ||= new Uint8Array(event.data)[0] === END_RECORD;
        goOn();
      },
      send(message) {
        if (!isEndReceived && message.startsWith("ack ")) acknowledgedBytes = disk.bytes(copyOfTheWindow(disk)).length;
        return !isEndReceived;
      },
    });
    await rescanWhoseRecordIsHeld(film);
    const note = disk.local[NOTE_OF_FRAME_ONE];
    page.close();

    for (const change of [{ task: "1.999" }, { sha256: "0".repeat(64) }]) {
      const changed = disk.copy();
      changeTheNote(changed, change);
      const opened = await openReview(t, { film: { server, disk: changed } });
      await leftToWork(opened);
      opened.close();
      assert.deepEqual(frameInTheRecord(changed, 1).raw, first);
      assertTheDngIsWhole(changed, first);
    }

    const copy = copyOfTheWindow(disk),
      bytes = disk.bytes(copy);
    disk.put(copy.replace(/\.\d+\.rec$/, "." + first.task + ".rec"), bytes);
    assert.ok(acknowledgedBytes && acknowledgedBytes < bytes.length);
    disk.put(copy, bytes.slice(0, acknowledgedBytes));
    changeTheNote(disk, { unnamed: [...JSON.parse(note).unnamed, "raw/preview1.dng"] });
    disk.before = null;
    const reloaded = await page.reload({ onSocket: null });
    await assertTheRescanIsSaved(reloaded, first);
    reloaded.close();

    disk.put(RAW + "1_01.dng", older);
    disk.local[NOTE_OF_FRAME_ONE] = note;
    await assertTheRescanIsSaved(await reloaded.reload(), first);
  },

  async copystays(t) {
    t.expectError(/no room for/);
    const { page, disk, server, first } = await frameOneSaved(t);
    disk.isFull = (path) => path === RECORD;
    pressRescan(page);
    await page.until(() => isARescansDngClosed(disk), "the rescan's DNG closed");
    await page.until("!writersByWindowTask.size", "the writer is over");
    await page.noMoreWork();
    assert.ok(areCopyAndNoteKept(disk), "gone though the record is not written");
    const ask = (method, path = "", body = undefined) =>
        fetch(server.base + "/api/tasks" + path, { method, headers: { "X-Scanner-Token": token }, body }).then((response) => response.json()),
      token = page.run("sessionToken"),
      again = JSON.stringify(page.posted.at(-1));
    page.close();
    await ask("DELETE", "/3");
    const { id } = await ask("POST", "", again);
    await ask("DELETE", "/" + id);
    await until(async () => (await ask("GET")).tasks.at(-1).state === "stopped", "a stopped task of the same window");
    disk.isFull = () => false;
    let reloaded = null;
    disk.before = (what, path) => {
      if (what === "open" && path === RECORD && reloaded.run("writersByWindowTask.size")) reloaded.run('sessionToken = ""');
    };
    reloaded = await page.reload();
    await reloaded.until(() => frameInTheRecord(disk, 1).raw.task !== first.task && reloaded.run("!writersByWindowTask.size"), "the record written");
    await reloaded.noMoreWork();
    assert.ok(areCopyAndNoteKept(disk), "gone without control");
    assertTheDngIsWhole(disk, first);
  },

  async anotherscanopens(t) {
    const film = await frameOneSaved(t),
      { page, disk, first } = film,
      letGo = await rescanWhoseRecordIsHeld(film),
      { held: untilTheSecondIsOpen, letGo: secondIsOpen } = hold(),
      holdsTheRecord = disk.before;
    let isRecordWritten = false;
    addSecondScan(disk, SECOND);
    disk.before = (what, path) => {
      if (what === "close" && path === RECORD) isRecordWritten = true;
      return isRecordWritten && what === "content" && path === RECORD ? untilTheSecondIsOpen : holdsTheRecord(what, path);
    };
    page.go("s=" + SECOND);
    letGo();
    await theReviewIsAtRest(page, SECOND_ID);
    assertTheDngIsWhole(disk, first);
    secondIsOpen();
    await assertTheRescanIsSaved(page, first);
  },

  async copywithoutadng(t) {
    const film = await t.landed(),
      { disk, server } = film,
      { held, letGo } = hold();
    addSecondScan(disk, SECOND);
    const page = await openReview(t, { film });
    disk.before = (what, path) => (what === "open" && path === RAW + "1_01.dng" ? held : null);
    await confirmFrame(page, 1);
    await page.until('lastQ.tasks.at(-1).name !== "strip" && lastQ.tasks.at(-1).state === "done"', "the scan done");
    page.go("s=" + SECOND);
    letGo();
    await theReviewIsAtRest(page, SECOND_ID);
    await page.run('post("/api/tasks", { strip: cur, kind: "preview", name: "strip", then: "wait", holder: holderOf() })');
    await page.until('lastQ.tasks.at(-1).strip === cur && lastQ.tasks.at(-1).state === "done"', "the other film's preview");
    await page.until("stripTasksById.get(lastQ.tasks.at(-1).id)?.closed && !isScanAboutToStart()", "the other film's preview taken in");
    await everythingIsWritten(page);
    assert.ok(areCopyAndNoteKept(disk) && !frameInTheRecord(disk, 1).raw);
    const unsaved = disk.copy();
    page.go("s=" + FOLDER);
    await theReviewIsAtRest(page);
    await leftToWork(page);
    assert.ok(frameInTheRecord(disk, 1).raw, "not saved after the other film's preview");
    assert.equal(page.posted.length, 2, "scanned again");
    page.close();
    const states = {
        "another resolution": (one) => (one.ppi = 1730),
        "another crop": (one, copy) => changeTheNote(copy, { box: [0, 0, 1, 1] }),
        "a newer task": (one, copy) => changeTheNote(copy, { task: "1.999" }),
        skipped: (one) => (one.decision = "skipped"),
        "no note": (one, copy) => delete copy.local[NOTE_OF_FRAME_ONE],
      },
      saved = [];
    for (const [state, change] of Object.entries(states)) {
      const changed = unsaved.copy(),
        record = changed.json(RECORD);
      change(record.frames.find(({ n }) => n === 1), changed);
      changed.put(RECORD, record);
      const opened = await openReview(t, { film: { server, disk: changed } });
      await leftToWork(opened);
      const isSaved = !!frameInTheRecord(changed, 1).raw;
      assert.equal(!!copyOfTheWindow(changed), !isSaved, state + ": the copy is kept until it is saved");
      if (isSaved) saved.push(state);
      if (state === "skipped") {
        await confirmFrame(opened, 1);
        await frameIsSaved(opened, 1);
      }
      opened.close();
    }
    assert.deepEqual(saved, ["no note"]);
  },
};
