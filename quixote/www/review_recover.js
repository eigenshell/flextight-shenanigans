// SPDX-License-Identifier: GPL-2.0-or-later
// Going on where a scan was left: what ended while the page was away,
// the confirmed frames not written queued again.
// A part of the review screen: review.js lists the parts.
"use strict";

// a scan label's 32-bit FNV-1a hash, as Sancho's ledger keeps it
// (sc_ledger_hash_label: its UTF-8 bytes)
// (qx_queue.c qx_queue_hash_label: its UTF-8 bytes)
// Sancho's ledger: its last 4 tasks that ended (RAM only, every scan's)
// -> this scan's, oldest first: [{boot, id, scan, kind, frame, result,
// reason, whole}]; none read: []
async function ledgerOf(s) {
  const l = await api("/api/ledger").catch(() => []);
  return (await ft("queue", "ledger", JSON.stringify({ label: s, ledger: l }))).map((i) => l[i]);
}
// the scan's word on what is left (plan decision U13): confirmed
// frames without a written DNG (frames[].raw), in no task here, not
// being written from a spool and not failed last (frames[].failed:
// those wait on retry), queued again (the countdown) once the library
// may be written (U21). Sancho's ledger says which of this scan's tasks
// ended while the page was away (a reload, another device's take-over;
// its last 4: older ones unknown, the frames not written queued all the
// same): said, and never busy even when a snapshot still lists them.
// t: qTouch when the page came back: the user's own queue actions since
// (Clear, a decision, Stop) win
let qTouch = 0;
async function recoverQueue(s, t = qTouch) {
  if (!ctl() || pvOpen() || t !== qTouch) return;
  // the box asked afresh: the snapshot review() handled may be older
  // than one already in (its tasks not followed here yet)
  const q = await api("/api/tasks").catch(() => null),
    ring = await ledgerOf(s);
  if (!q || s !== cur || t !== qTouch) return;
  // awaySay and the frames left: the engine's (qx_queue.c "recover")
  const keys = ring.map((r) => taskKey(r.boot, r.id)),
    left = await onNow(
      "recover",
      () =>
        JSON.stringify({
          ...qPage(),
          strip: s,
          q,
          ring,
          keys,
          said: [...awaySaid],
          boot: lastQ.boot,
          writing: [...wrOn.values()].map((w) => [...w.todo]),
          led_failed: [...ledFailed],
        }),
      (r) => {
        if (s !== cur || t !== qTouch) return [];
        for (const i of r.said) awaySaid.add(keys[i]);
        if (r.text) st(r.text);
        return r.left;
      },
    );
  if (!left.length) return;
  await libReady();
  if (s !== cur || t !== qTouch) return;
  for (const n of left) if (!jobOf(n)) failed.delete(n);
  jobs();
  drawMarks();
  maybeStart();
}
// what ended while the page was away, said once per task: the ledger's
// windows whose first frame is not written, of tasks this page did not
// follow to their end (none in its map, or one already ended when it
// first saw it)
// (awaySay: qx_queue.c "recover")
const awaySaid = new Set();
// work left (confirmed frames without a written DNG) on a scan whose
// preview spool is gone (another browser, storage cleared; plan decision
// U11): its frames from the scan's job as the user left them, the box's
// tasks for it stopped (their spools went too: no per-record resume),
// then the preview scanned again for the screen only (sv.keep: the
// JPEGs' balance stays the scan's, raw/strip.dng); its end queues the
// frames not written (recoverQueue). -> false: no work left (the caller
// offers Preview again)
async function recover(s, job) {
  meta = PVM();
  await edits();
  try {
    await ft("job", job);
    await ft("planLoad", job);
  } catch (e) {
    st("job: " + e.message, 1);
    return false;
  }
  if (s !== cur) return true;
  const fs = (await ft("jobJson", meta)).frames;
  if (!fs.some((f) => dec[f.n] === "confirmed" && !landed.includes(f.n))) return false;
  frames = fs;
  sortFrames();
  jobPut = 1;
  drawStrip();
  jobs();
  const q = await api("/api/tasks").catch(() => ({ tasks: [] }));
  for (const x of q.tasks)
    if (x.strip === s && !ended(x.state)) {
      // held closed here: the queue's snapshots do not follow it
      tk.set(x.id, { id: x.id, kind: x.kind, op: x.kind, name: x.name, frames: x.frames,
                     state: x.state, srv: x.state, closed: 1 });
      await api("/api/tasks/" + x.id, { method: "DELETE" }).catch((e) =>
        st("stop " + x.name + ": " + e.message, 1));
    }
  await libReady();
  if (s !== cur) return true;
  await redo(cur, "strip");
  await post("/api/tasks", { strip: cur, kind: "preview", name: "strip", then: "wait" });
  liveReset();
  await streamStart(job);
  st("going on from the frames not written: the preview first");
  return true;
}
