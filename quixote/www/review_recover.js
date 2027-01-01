// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const ledgerRecordsOf = async (s, ledger) =>
  (await ft("queue", "ledger", JSON.stringify({ label: s, ledger }))).map((i) => ledger[i]);
async function ledgerOf(s) {
  const records = await ledgerRecordsOf(s, await api("/api/ledger").catch(() => []));
  return records.filter((record) => !isOfAReplacedPreview(record));
}
let qTouch = 0;
async function recoverQueue(s, queueTouchWhenBack = qTouch) {
  if (!ctl() || pvOpen() || queueTouchWhenBack !== qTouch) return;
  const freshTasks = await api("/api/tasks").catch(() => null),
    ring = await ledgerOf(s);
  if (!freshTasks || s !== cur || queueTouchWhenBack !== qTouch) return;
  const keys = ring.map((r) => taskKey(r.boot, r.id)),
    left = await queueCallUntilInputHolds(
      "recover",
      () =>
        JSON.stringify({
          ...qPage(),
          strip: s,
          q: freshTasks,
          ring,
          keys,
          said: [...awaySaid],
          boot: lastQ.boot,
          writing: [...writersByWindowTask.values()].map((w) => [...w.todo]),
          led_failed: [...framesRecordedAsFailed],
        }),
      (r) => {
        if (s !== cur || queueTouchWhenBack !== qTouch) return [];
        for (const i of r.said) awaySaid.add(keys[i]);
        if (r.left.length || r.text)
          scanLog(s, "queue.recovered", { frames: r.left.length ? r.left : undefined, said: r.text });
        if (r.text) st(r.text);
        return r.left;
      },
    );
  if (!left.length) return;
  await libReady();
  if (s !== cur || queueTouchWhenBack !== qTouch) return;
  for (const n of left) if (!jobOf(n)) framesToRetry.delete(n);
  jobs();
  drawMarks();
  await maybeStart();
}
const awaySaid = new Set();
async function recover(s, job) {
  if (waitForTheTaskList) {
    waitForTheTaskList.isRecoverHeld = true;
    return false;
  }
  meta = await standardPreviewHeader();
  await edits();
  try {
    await ft("job", job);
    await ft("planLoad", job);
  } catch (e) {
    st(plainAfterLog("job", e, textForUser(e, "the scan's frames could not be restored")), 1);
    return false;
  }
  if (s !== cur) return true;
  const fs = (await ft("jobJson", meta)).frames;
  if (!fs.some((f) => dec[f.n] === "confirmed" && !framesWithDngInLibrary.includes(f.n))) return false;
  frames = fs;
  sortFrames();
  scanHasPageJob = 1;
  drawStrip();
  jobs();
  const q = await api("/api/tasks").catch(() => ({ tasks: [] }));
  for (const x of q.tasks)
    if (x.strip === s && !ended(x.state)) {
      stripTasksById.set(x.id, { id: x.id, kind: x.kind, op: x.kind, name: x.name, frames: x.frames,
                     state: x.state, srv: x.state, closed: 1 });
      await api("/api/tasks/" + x.id, { method: "DELETE" }).catch((e) =>
        st(plainAfterLog("recover", e, "frames " + x.frames.map(frameLabel).join(", ") + " could not be stopped: " + e.message), 1));
    }
  await libReady();
  if (s !== cur) return true;
  await redo(s, "strip");
  if (startingScan || s !== cur) return true;
  await postPreview(s, openScan.holder.choice);
  await filmShiftForget();
  liveReset();
  await streamStart(job);
  st("going on from the frames not written: the preview first");
  return true;
}
