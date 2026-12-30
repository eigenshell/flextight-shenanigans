// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
const REC = { HEAD: 1, CAL: 2, FAUL: 3, IMAGE: 4, END: 5, ERROR: 6 },
  REC_HEADER_BYTES = 9,
  SD_MISSING = "scan data is on another browser: rescan",
  SD_TORN = "scan data incomplete in this browser: rescan",
  SPOOL_BACKLOG_MAX_BYTES = 2 * 1024 * 1024 * 1024,
  SPOOL_READ_AHEAD_BYTES = 256 * 1024 * 1024,
  SPOOL_READ_AHEAD_BLOCKS = 4,
  SPOOL_STATUS_MIN_INTERVAL_MS = 200,
  STORED_CROPS_READ_BYTES = 1024 * 1024,
  SOCKET_CLOSE_RECORDS_GONE = 4410;

function recParser(onRecord) {
  const headerBytes = new Uint8Array(REC_HEADER_BYTES);
  let headerFill = 0,
    body = null,
    bodyFill = 0,
    type = 0,
    index = 0,
    consumed = 0;
  return (chunk) => {
    let offset = 0;
    while (offset < chunk.length) {
      if (!body) {
        let header;
        if (!headerFill && chunk.length - offset >= REC_HEADER_BYTES) {
          header = new DataView(chunk.buffer, chunk.byteOffset + offset, REC_HEADER_BYTES);
          offset += REC_HEADER_BYTES;
        } else {
          const take = Math.min(REC_HEADER_BYTES - headerFill, chunk.length - offset);
          headerBytes.set(chunk.subarray(offset, offset + take), headerFill);
          headerFill += take;
          offset += take;
          if (headerFill < REC_HEADER_BYTES) break;
          headerFill = 0;
          header = new DataView(headerBytes.buffer);
        }
        type = header.getUint8(0);
        index = header.getUint32(1, true);
        const bodyLength = header.getUint32(5, true);
        consumed += REC_HEADER_BYTES;
        if (chunk.length - offset >= bodyLength) {
          consumed += bodyLength;
          onRecord(type, index, chunk.subarray(offset, offset + bodyLength), consumed);
          offset += bodyLength;
          continue;
        }
        body = new Uint8Array(bodyLength);
        bodyFill = 0;
      }
      const take = Math.min(body.length - bodyFill, chunk.length - offset);
      body.set(chunk.subarray(offset, offset + take), bodyFill);
      bodyFill += take;
      offset += take;
      consumed += take;
      if (bodyFill === body.length) {
        const wholeBody = body;
        body = null;
        onRecord(type, index, wholeBody, consumed);
      }
    }
  };
}

const SPOOL_NAME = /^(.*)@(\d+)\.(\d+)\.rec$/;

const END_DEC = new TextDecoder();
const HEAD_NUMBER = {
  crop: /^\s*crop\s*=\s*(\d+)/m,
  cal_lines: /^\s*cal_lines\s*=\s*(\d+)/m,
  cal_task: /^\s*cal_task\s*=\s*(\d+)/m,
};
const headNumber = (headText, key) => Number((headText.match(HEAD_NUMBER[key]) || [0, 0])[1]);
const KEPT_CALIBRATION_FILE = "calibration.rec";

function calRecords(index, bodies) {
  const records = new Uint8Array(bodies.reduce((n, b) => n + REC_HEADER_BYTES + b.length, 0)),
    header = new DataView(records.buffer);
  let at = 0;
  for (const body of bodies) {
    header.setUint8(at, REC.CAL);
    header.setUint32(at + 1, index, true);
    header.setUint32(at + 5, body.length, true);
    records.set(body, at + REC_HEADER_BYTES);
    at += REC_HEADER_BYTES + body.length;
  }
  return records;
}
function calBodies(records) {
  const bodies = [];
  recParser((t, i, d) => bodies.push(d.slice()))(records);
  return bodies;
}
function endsTaskData(b) {
  const m = END_DEC.decode(b).match(/^crop=(\d+)/);
  return !m || +m[1] === 0;
}

function sdWorker() {
  importScripts("retry.js", "clock.js");
  const runs = new Map(),
    closedBeforeRun = new Set(),
    runsPerSpool = new Map(),
    fedTasks = new Set(),
    heldTasks = new Set(),
    nm = (s) => encodeURIComponent(s);
  const runOwningSpool = async (spoolPath, taskKey, fn) => {
    const name = "spool:" + spoolPath,
      n = runsPerSpool.get(spoolPath) || 0;
    runsPerSpool.set(spoolPath, n + 1);
    try {
      if (!n && taskKey) {
        const q = await navigator.locks.query();
        if (q.held.some((l) => l.name === name)) self.postMessage({ k: taskKey, ev: "held" });
      }
      await navigator.locks.request(name, fn);
    } finally {
      const left = runsPerSpool.get(spoolPath) - 1;
      if (left) runsPerSpool.set(spoolPath, left);
      else runsPerSpool.delete(spoolPath);
    }
  };
  let keptCalibration = null,
    storedCalibrationRead = null;
  const calibrationFile = async (options) =>
    (await navigator.storage.getDirectory()).getFileHandle(KEPT_CALIBRATION_FILE, options);
  const keepCalibration = (kept) => {
    const isANewerOneKept = keptCalibration && keptCalibration.boot === kept.boot && keptCalibration.task > kept.task;
    if (isANewerOneKept) return;
    keptCalibration = kept;
    navigator.locks.request(KEPT_CALIBRATION_FILE, async () => {
      if (keptCalibration !== kept) return;
      const out = await (await calibrationFile({ create: true })).createWritable();
      await out.write(new Uint8Array(new Float64Array([kept.boot, kept.task]).buffer));
      await out.write(calRecords(0, kept.bodies));
      await out.close();
    }).catch((e) => console.error(e));
  };
  const readStoredCalibration = async () => {
    try {
      const file = await navigator.locks.request(KEPT_CALIBRATION_FILE, async () =>
          (await (await calibrationFile()).getFile()).arrayBuffer()),
        [boot, task] = new Float64Array(file, 0, 2);
      if (!keptCalibration) keptCalibration = { boot, task, bodies: calBodies(new Uint8Array(file, 16)) };
    } catch (e) {
      if (e.name !== "NotFoundError") console.error(e);
    }
  };
  const waitingForTheSocket = [];
  let socketHolder = null,
    socketRequests = 0;
  const handTheSocketToTheOldestWaiting = () => {
      if (socketHolder || !waitingForTheSocket.length) return;
      waitingForTheSocket.sort((a, b) => a.o.socketOrder - b.o.socketOrder);
      const next = waitingForTheSocket.shift();
      socketHolder = next.o;
      socketHolder.gotOnThisSocket = 0;
      next.y();
    },
    yieldTheSocketOf = (h) => {
      try {
        h.yieldSocket();
      } catch (e) {
        console.error(e);
      }
    },
    takeSocketTurn = (o) =>
      new Promise((y) => {
        if (!o.socketOrder) o.socketOrder = ++socketRequests;
        const h = socketHolder,
          newerSocketTheScannerCannotFeedBeforeThisTasksRest =
            h && h.socketOrder > o.socketOrder && !h.gotOnThisSocket;
        if (newerSocketTheScannerCannotFeedBeforeThisTasksRest) yieldTheSocketOf(h);
        waitingForTheSocket.push({ o, y });
        handTheSocketToTheOldestWaiting();
      }),
    freeSocketTurn = () => {
      socketHolder = null;
      handTheSocketToTheOldestWaiting();
    },
    sockUrl = () =>
      (location.protocol === "https:" ? "wss://" : "ws://") + location.host + "/api/data";
  self.onmessage = (e) => {
    const m = e.data;
    if (m.op === "open") {
      if (m.isHeld) heldTasks.add(m.k);
      runOwningSpool(m.strip + "/" + m.name, m.k, () => run(m)).catch((e) => console.error(e));
    } else if (m.op === "close") {
      const o = runs.get(m.k);
      if (o) {
        o.stop = 1;
        if (o.ab) o.ab.abort();
        if (o.wake) o.wake();
        if (o.drained) o.drained();
        if (o.followed) o.followed();
      } else closedBeforeRun.add(m.k);
    } else if (m.op === "feed") {
      const o = runs.get(m.k);
      if (m.on) fedTasks.add(m.k);
      else fedTasks.delete(m.k);
      if (o) o.feed();
    } else if (m.op === "follow") {
      const o = runs.get(m.k);
      heldTasks.delete(m.k);
      if (o && o.followed) o.followed();
    } else if (m.op === "ret") {
      const o = runs.get(m.k);
      if (o) o.ret(m.n);
    } else if (m.op === "now") {
      const o = runs.get(m.k);
      if (!o) return;
      o.skipTheNextRetryWait = 1;
      if (o.wake) o.wake();
    } else if (m.op === "finish") {
      const o = runs.get(m.k);
      if (o) {
        o.opensNoNewSocket = 1;
        if (o.wake) o.wake();
      } else {
        closedBeforeRun.add(m.k);
        self.postMessage({ k: m.k, ev: "close", ended: 0 });
      }
    } else if (m.op === "rm") {
      runOwningSpool(m.strip + "/" + m.name, 0, () => rm(m)).catch(() => {});
    }
  };
  async function rm(m) {
    const root = await navigator.storage.getDirectory(),
      dir = await (await root.getDirectoryHandle("strips")).getDirectoryHandle(nm(m.strip)),
      pre = nm(m.name) + "@",
      gone = [];
    for await (const n of dir.keys())
      if (n.startsWith(pre) && n.endsWith(".rec")) gone.push(n);
    for (const n of gone) await dir.removeEntry(n).catch(() => {});
  }
  async function run(m) {
    if (closedBeforeRun.delete(m.k)) return;
    const o = { stop: 0, ab: null, wake: null, feed: null, ret: null, ack: null, drained: null, followed: null,
                socketOrder: 0, gotOnThisSocket: 0, yielded: 0, yieldSocket: null, skipTheNextRetryWait: 0,
                opensNoNewSocket: 0 },
      k = m.k;
    runs.set(k, o);
    let syncHandle = null,
      ended = 0;
    let out = [],
      pendingLines = null,
      calibrationArriving = null;
    const startsACalibrationToKeep = (head) => {
      const text = END_DEC.decode(head);
      return !!m.id && headNumber(text, "cal_task") === m.id && headNumber(text, "cal_lines") > 0;
    };
    const calibrationOfTheTaskBefore = (head) => {
      const task = headNumber(END_DEC.decode(head), "cal_task"),
        kept = keptCalibration;
      return task && task !== m.id && kept && kept.task === task && kept.boot === m.boot ? kept.bodies : [];
    };
    const accEnd = () => {
        if (!pendingLines) return;
        const b = new Uint8Array(pendingLines.len);
        let at = 0;
        for (const p of pendingLines.ps) {
          b.set(p, at);
          at += p.length;
        }
        out.push({ t: pendingLines.t, i: pendingLines.i, n: pendingLines.ps.length, b: b.buffer });
        pendingLines = null;
      },
      give = (t, i, d, at, sock) => {
        if (t === REC.HEAD) calibrationArriving = startsACalibrationToKeep(d) ? [] : null;
        else if (calibrationArriving && t === REC.CAL) calibrationArriving.push(d.slice());
        else if (calibrationArriving && t === REC.IMAGE) {
          keepCalibration({ boot: m.boot, task: m.id, bodies: calibrationArriving });
          calibrationArriving = null;
        }
        if (t === REC.IMAGE && inWindowPart) img(at, d, sock);
        if (t === REC.CAL || t === REC.IMAGE) {
          if (pendingLines && pendingLines.t !== t) accEnd();
          if (!pendingLines) pendingLines = { t, i, ps: [], len: 0 };
          pendingLines.ps.push(d);
          pendingLines.len += d.length;
          if (pendingLines.len >= 4 << 20) accEnd();
          return;
        }
        accEnd();
        out.push({ t, i, n: 1, b: d.slice().buffer });
        if (t === REC.HEAD) inWindowPart = !headNumber(END_DEC.decode(d), "crop");
        if ((t === REC.END && endsTaskData(d)) || t === REC.ERROR) ended = 1;
      },
      send = () => {
        accEnd();
        if (!out.length) return;
        self.postMessage({ k, recs: out }, out.map((r) => r.b));
        out = [];
      },
      say = (ev, x) => (send(), self.postMessage(Object.assign({ k, ev }, x)));
    let inWindowPart = 0,
      spooledImageBytes = 0,
      handedBackBytes = 0,
      blocksOnPage = 0,
      unreadSegments = [],
      liveBlock = null,
      lastWordSaid = 0,
      acksHeld = 0,
      cap = SPOOL_BACKLOG_MAX_BYTES,
      lastStatusAtMs = 0;
    const isSmallDevice = navigator.deviceMemory && navigator.deviceMemory <= 4;
    const blockBytes =
        (SPOOL_READ_AHEAD_BYTES / SPOOL_READ_AHEAD_BLOCKS) >> (isSmallDevice ? 1 : 0),
      fed = () => fedTasks.has(k),
      backlog = () => (fed() ? spooledImageBytes - handedBackBytes : 0),
      post = (b) => {
        blocksOnPage++;
        self.postMessage({ k, blk: b.buffer }, [b.buffer]);
      },
      flushLive = () => {
        if (!liveBlock) return;
        const b = new Uint8Array(liveBlock.len);
        let at = 0;
        for (const p of liveBlock.ps) {
          b.set(p, at);
          at += p.length;
        }
        liveBlock = null;
        post(b);
      },
      img = (at, d, sock) => {
        spooledImageBytes += d.length;
        if (sock && fed() && !unreadSegments.length) {
          if (liveBlock && liveBlock.len + d.length > blockBytes) flushLive();
          if (liveBlock || blocksOnPage < SPOOL_READ_AHEAD_BLOCKS) {
            if (!liveBlock) liveBlock = { ps: [], len: 0 };
            liveBlock.ps.push(d);
            liveBlock.len += d.length;
            return;
          }
        }
        flushLive();
        unreadSegments.push([at, d.length]);
      },
      status = (now) => {
        if (!fed() || (!now && Date.now() - lastStatusAtMs < SPOOL_STATUS_MIN_INTERVAL_MS)) return;
        lastStatusAtMs = Date.now();
        self.postMessage({ k, ev: "spool", b: backlog(), cap, full: acksHeld });
      },
      lastWord = () => {
        if (!ended || lastWordSaid || !fed() || unreadSegments.length || liveBlock) return;
        lastWordSaid = 1;
        self.postMessage({ k, last: 1 });
      },
      pump = () => {
        if (!fed() || !syncHandle) return;
        flushLive();
        while (unreadSegments.length && blocksOnPage < SPOOL_READ_AHEAD_BLOCKS) {
          let n = 0,
            j = 0;
          while (j < unreadSegments.length && (!j || n + unreadSegments[j][1] <= blockBytes)) n += unreadSegments[j++][1];
          const b = new Uint8Array(n);
          let at = 0;
          for (const [from, len] of unreadSegments.splice(0, j)) {
            syncHandle.read(b.subarray(at, at + len), { at: from });
            at += len;
          }
          post(b);
        }
        lastWord();
        if (o.drained && !unreadSegments.length) o.drained();
      };
    o.feed = () => {
      if (fed()) pump();
      else {
        unreadSegments = [];
        liveBlock = null;
        if (o.drained) o.drained();
        if (acksHeld && o.ack) o.ack();
      }
    };
    o.ret = (n) => {
      blocksOnPage--;
      handedBackBytes += n;
      pump();
      status(0);
      if (acksHeld && backlog() < cap && o.ack) o.ack();
    };
    try {
      if (m.id) await (storedCalibrationRead = storedCalibrationRead || readStoredCalibration());
      const root = await navigator.storage.getDirectory(),
        dir = await (
          await root.getDirectoryHandle("strips", { create: true })
        ).getDirectoryHandle(nm(m.strip), { create: true }),
        pre = nm(m.name) + "@",
        want = m.id ? pre + (m.boot || 0) + "." + m.id + ".rec" : "",
        names = [];
      for await (const n of dir.keys())
        if (n.startsWith(pre) && n.endsWith(".rec")) names.push(n);
      let have = "";
      for (const n of names)
        if (want && n !== want) await dir.removeEntry(n).catch(() => {});
        else have = n;
      if (!want && !have) return say("missing");
      const fh = await dir.getFileHandle(want || have, { create: true });
      syncHandle = await fh.createSyncAccessHandle();
      const size = syncHandle.getSize();
      let good = 0,
        next = 0;
      const replayChunk = recParser((t, i, d, end) => {
        give(t, i, d, end - d.length, 0);
        good = end;
        next = i + 1;
      });
      let at = 0;
      while (at < size && !o.stop) {
        const b = new Uint8Array(Math.min(4 << 20, size - at));
        syncHandle.read(b, { at });
        at += b.length;
        replayChunk(b);
        send();
      }
      if (o.stop) return say("close", { ended });
      if (good < size) syncHandle.truncate(good);
      syncHandle.flush();
      const est = await navigator.storage.estimate().catch(() => null);
      if (est && est.quota) cap = Math.min(cap, (est.quota - (est.usage || 0)) / 2);
      if (m.cap) cap = m.cap;
      pump();
      let gap = 0;
      const pull = () =>
        new Promise((done) => {
          const s = new WebSocket(sockUrl());
          let turnT = 0;
          s.binaryType = "arraybuffer";
          const settle = () => {
            turnT = 0;
            syncHandle.flush();
            const full = backlog() >= cap;
            if (s.readyState === WebSocket.OPEN) {
              if (!full) s.send("ack " + m.id + " " + next);
              const socketDone = gap || (ended && !full);
              if (socketDone) s.close(1000);
            }
            send();
            pump();
            if (full !== !!acksHeld) {
              acksHeld = full ? 1 : 0;
              status(1);
            } else status(0);
          };
          o.ack = () => {
            if (!turnT) settle();
          };
          s.onopen = () => {
            s.send("hello " + m.tok);
            s.send("open " + m.id + " " + next);
          };
          s.onmessage = (e) => {
            if (typeof e.data === "string" || ended || gap) return;
            const v = new Uint8Array(e.data);
            if (v.length < REC_HEADER_BYTES) return;
            const dv = new DataView(e.data),
              t = dv.getUint8(0),
              i = dv.getUint32(1, true),
              n = dv.getUint32(5, true);
            if (i < next || v.length !== REC_HEADER_BYTES + n) return;
            const theServersReasonFollowsTheRecordsItDropped = t === REC.ERROR;
            if (i > next && !theServersReasonFollowsTheRecordsItDropped) gap = 1;
            else {
              syncHandle.write(v, { at: good });
              good += v.length;
              next = i + 1;
              o.gotOnThisSocket++;
              give(t, i, v.subarray(REC_HEADER_BYTES), good - n, 1);
              if (t === REC.HEAD) {
                const bodies = calibrationOfTheTaskBefore(v.subarray(REC_HEADER_BYTES)),
                  records = calRecords(i, bodies);
                if (records.length) syncHandle.write(records, { at: good });
                good += records.length;
                for (const body of bodies) give(REC.CAL, i, body, 0, 1);
              }
            }
            if (!turnT) turnT = nextTurn(settle);
          };
          const endOnceAndFreeTheFileWithoutTheCloseHandshake = (code, why) => {
            if (turnT) {
              turnT();
              settle();
            }
            s.onmessage = s.onclose = null;
            o.ab = null;
            o.ack = null;
            done({ code, why, got: o.gotOnThisSocket });
          };
          o.ab = { abort: () => (s.close(1000), endOnceAndFreeTheFileWithoutTheCloseHandshake(1000, "closed")) };
          s.onclose = (e) => endOnceAndFreeTheFileWithoutTheCloseHandshake(e.code, e.reason || "closed (" + e.code + ")");
        });
      if (!ended && m.live && m.id) {
        const waits = m.retry;
        o.yieldSocket = () => {
          o.yielded = 1;
          if (o.ab) o.ab.abort();
        };
        for (let tries = 0; !o.stop && !ended; ) {
          await takeSocketTurn(o);
          let r = null;
          try {
            if (!o.stop && !ended && !o.yielded && !o.opensNoNewSocket) r = await pull();
          } finally {
            freeSocketTurn();
          }
          if (o.stop || ended || o.opensNoNewSocket) break;
          if (gap) {
            say("gone", { gap: next });
            break;
          }
          if (o.yielded) {
            o.yielded = 0;
            continue;
          }
          if (r.code === SOCKET_CLOSE_RECORDS_GONE) {
            say("gone", { status: r.code - 4000 });
            break;
          }
          if (r.got) {
            if (tries) say("resumed");
            tries = 0;
          }
          if (tries >= waits.length) {
            say("lost", {
              out: 1,
              m: "lost touch with the scanner",
              detail: "lost at " + (good / 1048576).toFixed(0) + " MB after " + tries + " retries: " + r.why,
            });
            break;
          }
          const w = retryPause(tries, waits);
          tries++;
          say("retry", { n: tries, of: waits.length, ms: retryWaitMs(tries - 1, waits), why: r.why });
          o.wake = () => {
            o.skipTheNextRetryWait = 0;
            w.wake();
          };
          if (o.skipTheNextRetryWait) o.wake();
          await w.p;
          o.wake = null;
        }
      }
      if (!o.stop) say("close", { ended });
      if (heldTasks.has(k) && !o.stop) await new Promise((y) => (o.followed = y));
      if (fed() && !o.stop && syncHandle) {
        await new Promise((y) => {
          o.drained = y;
          pump();
        });
        o.drained = null;
      }
      if (!good) {
        syncHandle.close();
        syncHandle = null;
        await dir.removeEntry(want || have).catch(() => {});
      }
    } catch (e) {
      say("err", { m: String((e && e.message) || e) });
    } finally {
      if (syncHandle) syncHandle.close();
      runs.delete(k);
      heldTasks.delete(k);
    }
  }
}

function sdPage() {
  const IO = new Worker("stream.js"),
    byName = new Map(),
    byK = new Map(),
    dec = new TextDecoder();
  let kn = 0;
  const tables = {},
    tablesReady = ft("decodeTable", "sqrt1")
      .then((b) => (tables.sqrt1 = new Uint16Array(b.buffer, b.byteOffset, 256)))
      .catch((e) => console.error("decode table sqrt1: " + e.message));
  const runInArrivalOrderAfter = (ready, run) => ready.then(run);
  IO.onmessage = (e) =>
    runInArrivalOrderAfter(tablesReady, () => {
      const td = byK.get(e.data.k);
      if (td) td.msg(e.data);
    });
  const decodeCompandedLineAsSanchoEncodedIt = (bytes8, decodeTable, darkOffsets) => {
    const o = new Uint16Array(bytes8.length);
    for (let i = 0, channel = 0; i < bytes8.length; i++, channel = channel === 2 ? 0 : channel + 1)
      o[i] = Math.min(65535, darkOffsets[channel] + decodeTable[bytes8[i]]);
    return new Uint8Array(o.buffer);
  };
  const kvOf = (t) => {
    const o = {};
    for (const l of t.split("\n")) {
      const m = l.match(/^\s*(\w+)\s*=\s*(.*?)\s*$/);
      if (m) o[m[1]] = m[2];
    }
    return o;
  };
  function calOf() {
    if (!this.calc) {
      const n = this.calb.reduce((a, b) => a + b.length, 0),
        c = new Uint8Array(n);
      let at = 0;
      for (const b of this.calb) {
        c.set(b, at);
        at += b.length;
      }
      this.calc = c;
    }
    return this.calc.length ? this.calc : null;
  }
  const SCAN_FAILED = "scan failed";
  const SD_UNREADABLE = "the scanner sent data this page cannot read";
  const sdLog = (td, text) => {
    if (typeof logSay === "function") logSay("stream[" + td.k + " " + td.options.name + "]", text, td.options.strip);
  };
  class TD {
    constructor(o) {
      this.options = o;
      this.k = ++kn;
      this.parts = {};
      this.p = null;
      this.ls = [];
      this.q = Promise.resolve();
      this.state = "open";
      this.ok = 0;
      this.why = "";
      this.waits = [];
      this.lastEndText = "";
      this.retry = null;
      this.retriesExhausted = 0;
      this.cancelled = 0;
      this.done = new Promise((y) => (this.y = y));
      this.heldUntilOffsets = null;
      this.waitsForTheServersWord = 0;
      this.isLostForGood = false;
      this.browserError = "";
      this.heldUntilThePageFollows = null;
    }
    emit(ev) {
      for (const f of this.ls) this.q = this.q.then(() => f(ev)).catch((e) =>
        console.error(e));
    }
    onEachInTurnWithReplay(f) {
      this.ls.push(f);
      for (const k of Object.keys(this.parts)) {
        const p = this.parts[k];
        this.q = this.q.then(() => f({ ev: "head", p }));
        if (p.lineCount && p.raw) {
          const b = p.raw.slice(0, p.lineCount * p.lineBytes);
          this.q = this.q.then(() => f({ ev: "lines", p, b, at: 0, n: p.lineCount }));
        }
      }
      if (this.state === "done") {
        const ev = this.ok ? { ev: "end" } : { ev: "fail", m: this.why };
        this.q = this.q.then(() => f(ev));
      }
      this.q = this.q.catch((e) => console.error(e));
    }
    unreadableForGood() {
      this.isLostForGood = true;
      this.fin(0, SD_UNREADABLE);
    }
    async doneWithItsReplay() {
      await this.done;
      await this.q;
    }
    part(k) {
      const p = this.parts[k];
      if (p && p.whole) return Promise.resolve(p);
      if (this.state === "done") return Promise.resolve(null);
      return new Promise((y) => this.waits.push([k, y]));
    }
    seal(p) {
      if (p.whole) return;
      p.whole = 1;
      if (p.raw) p.raw = p.raw.subarray(0, p.lineCount * p.lineBytes);
      this.waits = this.waits.filter(([k, y]) => (k === p.crop ? (y(p), 0) : 1));
    }
    letThePageFollowOnceItsListenersAreOn() {
      queueMicrotask(() => {
        const held = this.heldUntilThePageFollows;
        if (!held) return;
        this.heldUntilThePageFollows = null;
        IO.postMessage({ op: "follow", k: this.k });
        for (const d of held) this.msg(d);
      });
    }
    msg(d) {
      if (this.heldUntilThePageFollows) return void this.heldUntilThePageFollows.push(d);
      const goesOnPastEnd = d.blk || d.last || d.ev === "spool";
      if ((this.state === "done" || this.waitsForTheServersWord) && !goesOnPastEnd) return;
      if (this.heldUntilOffsets) return void this.heldUntilOffsets.push(d);
      if (d.blk) this.emit({ ev: "blk", b: new Uint8Array(d.blk) });
      else if (d.last) this.emit({ ev: "blkEnd" });
      else if (d.ev === "spool") {
        this.spool = { b: d.b, cap: d.cap, full: d.full };
        if (SD.onspool) SD.onspool(this);
      } else if (d.recs) {
        for (let i = 0; i < d.recs.length; i++) {
          const engineWait = this.rec(d.recs[i]);
          if (!engineWait) continue;
          this.heldUntilOffsets = [{ recs: d.recs.slice(i) }];
          engineWait.then(() => {
            const h = this.heldUntilOffsets;
            this.heldUntilOffsets = null;
            for (const x of h) this.msg(x);
          });
          return;
        }
      } else if (d.ev === "missing") this.fin(0, SD_MISSING);
      else if (d.ev === "gone") {
        this.isLostForGood = true;
        this.failOnceTheServerSaysItsTaskEnded(Object.keys(this.parts).length ? SD_TORN : SD_MISSING);
      }
      else if (d.ev === "err") {
        sdLog(this, "err: " + d.m);
        this.browserError = d.m;
        this.fin(0, SD_UNREADABLE);
      }
      else if (d.ev === "held") {
        if (SD.onSpoolHeldByOtherTab) SD.onSpoolHeldByOtherTab(this);
      }
      else if (d.ev === "retry") {
        this.retry = { n: d.n, of: d.of, ms: d.ms, why: d.why, at: Date.now() };
        sdLog(this, "retry " + d.n + "/" + d.of + " in " + d.ms + " ms: " + d.why);
        if (SD.onRetryStateChange) SD.onRetryStateChange(this);
      } else if (d.ev === "resumed") {
        sdLog(this, "resumed");
        this.retry = null;
        if (SD.onRetryStateChange) SD.onRetryStateChange(this);
      } else if (d.ev === "lost") {
        if (d.out) this.retriesExhausted = 1;
        if (d.detail) sdLog(this, d.detail);
        this.retry = null;
        this.fin(0, d.m);
        if (SD.onRetryStateChange) SD.onRetryStateChange(this);
      }
      else if (d.ev === "cropsRead" && d.parts.every((k) => (this.parts[k] || {}).whole)) this.fin(1, "");
      else if (d.ev === "close" || d.ev === "cropsRead") this.fin(0, d.why || this.whyTheServerFailedItOr(SD_TORN));
    }
    whyTheServerFailedItOr(whyThisBrowserSees) {
      return (SD.whyTheServerFailedTask && SD.whyTheServerFailedTask(this.options)) || whyThisBrowserSees;
    }
    failOnceTheServerSaysItsTaskEnded(whyThisBrowserSees) {
      this.waitsForTheServersWord = 1;
      const said = SD.whenTheServerSaysTheTaskEnded
        ? SD.whenTheServerSaysTheTaskEnded(this.options)
        : Promise.resolve();
      said.then(() => this.fin(0, this.whyTheServerFailedItOr(whyThisBrowserSees)));
    }
    rec(r) {
      const b = new Uint8Array(r.b);
      if (r.t === REC.HEAD) {
        const head = dec.decode(b),
          kv = kvOf(head),
          p = {
            crop: +(kv.crop || 0),
            head,
            kv,
            lines: +(kv.lines || 0),
            calb: [],
            calc: null,
            cal: calOf,
            faul: null,
            raw: null,
            lineCount: 0,
            lineBytes: 0,
            whole: 0,
            table: null,
            darkOffsets: null,
          };
        if (kv.bits === "8") {
          p.table = tables[kv.encoding] || null;
          if (!p.table) {
            sdLog(this, "no decoder for encoding=" + kv.encoding);
            return this.unreadableForGood();
          }
        } else if (kv.bits && kv.bits !== "16") {
          sdLog(this, "unsupported bits=" + kv.bits);
          return this.unreadableForGood();
        }
        const calFromCrop = +(kv.cal_from || 0);
        if (calFromCrop) {
          const parts = this.parts;
          p.cal = () => (parts[calFromCrop] ? parts[calFromCrop].cal() : null);
        }
        if (this.p) this.seal(this.p);
        this.parts[p.crop] = p;
        this.p = p;
        this.emit({ ev: "head", p });
        return;
      }
      if (r.t === REC.END) {
        this.lastEndText = dec.decode(b);
        if (!endsTaskData(b)) {
          if (this.p) this.seal(this.p);
          return;
        }
        for (const k of Object.keys(this.parts)) this.seal(this.parts[k]);
        return this.fin(1, "");
      }
      if (r.t === REC.ERROR) return this.fin(0, dec.decode(b) || SCAN_FAILED);
      const p = this.p;
      if (!p) return;
      if (r.t === REC.CAL) {
        p.calb.push(b);
        p.calc = null;
      } else if (r.t === REC.FAUL) p.faul = b;
      else if (r.t === REC.IMAGE) {
        if (p.table && !p.darkOffsets) return this.offsetsOf(p);
        const isCalibratedByAnEarlierTask = p.kv.cal_task && +p.kv.cal_task !== this.options.id;
        if (!p.lineCount && p.calb.length && !isCalibratedByAnEarlierTask && SD.onCalibration) SD.onCalibration(this, p);
        const img = p.table ? decodeCompandedLineAsSanchoEncodedIt(b, p.table, p.darkOffsets) : b,
          len = img.length / r.n,
          need = (p.lineCount + r.n) * len;
        p.lineBytes = len;
        const windowNotKept = !this.options.keep && !p.crop;
        if (windowNotKept) {
          p.lineCount += r.n;
          this.emit({ ev: "lines", p, b: img, at: p.lineCount - r.n, n: r.n });
          if (p.lines && p.lineCount >= p.lines) this.seal(p);
          return;
        }
        if (!p.raw || p.raw.length < need) {
          const grownRaw = new Uint8Array(Math.max(need, p.lines * len, p.raw ? p.raw.length * 2 : 0));
          if (p.raw) grownRaw.set(p.raw.subarray(0, p.lineCount * len));
          p.raw = grownRaw;
        }
        p.raw.set(img, p.lineCount * len);
        p.lineCount += r.n;
        this.emit({ ev: "lines", p, b: img, at: p.lineCount - r.n, n: r.n });
        if (p.lines && p.lineCount >= p.lines) this.seal(p);
      }
    }
    offsetsOf(p) {
      const cal = p.cal() || new Uint8Array(0);
      return ft("darkOffsets", cal, +(p.kv.px || 0) * 3)
        .then((b) => (p.darkOffsets = new Uint16Array(b.buffer, b.byteOffset, 3)))
        .catch((e) => {
          sdLog(this, "dark offsets: " + e.message);
          this.fin(0, SD_UNREADABLE);
        });
    }
    fin(ok, why) {
      if (this.state === "done") return;
      sdLog(this, ok ? "end" : "fail: " + why);
      this.state = "done";
      this.ok = ok;
      this.why = why;
      for (const [, y] of this.waits) y(null);
      this.waits = [];
      this.emit(ok ? { ev: "end" } : { ev: "fail", m: why });
      this.q = this.q.then(() => this.y(!!ok));
    }
  }
  const A_FINISHING_SOCKET_ENDS_WITHIN_MS = 10000;
  const unlistAndEmpty = (td) => {
    const key = td.options.strip + "/" + td.options.name;
    if (byName.get(key) === td) byName.delete(key);
    byK.delete(td.k);
    td.parts = {};
    td.ls = [];
  };
  const SD = {
    open(o) {
      const key = o.strip + "/" + o.name,
        id = o.id || 0,
        boot = o.boot || 0,
        live = !!(o.live && id && sessionToken);
      const ex = byName.get(key);
      const keep = o.keep !== false;
      if (ex) {
        const fail = ex.state === "done" && !ex.ok,
          readAnewFromFile = keep && !ex.options.keep && ex.state === "done";
        const same = ex.options.id === id && ex.options.boot === boot;
        if (!fail && !readAnewFromFile && (!id || same || (ex.ok && !ex.options.id))) {
          ex.letThePageFollowOnceItsListenersAreOn();
          return ex;
        }
        if (readAnewFromFile) byName.delete(key);
        else SD.drop(ex);
      }
      const td = new TD({ strip: o.strip, name: o.name, id, boot, live, keep });
      if (o.isHeld) td.heldUntilThePageFollows = [];
      byName.set(key, td);
      byK.set(td.k, td);
      IO.postMessage({ op: "open", k: td.k, strip: o.strip, name: o.name, id, boot, live, tok: sessionToken,
        retry: RETRY.waitsMs, cap: SD.spoolCapBytesOrNull, isHeld: !!o.isHeld });
      return td;
    },
    async readStoredCrops({ strip, name, id, boot, parts = [] }, mostBytes) {
      const td = new TD({ strip, name, id: 0, boot, live: false, keep: false }),
        found = (await SD.list(strip)).find(([n, i, b]) => n === name && i === id && b === boot);
      await tablesReady;
      if (!found) return td.fin(0, SD_MISSING), td;
      let isOver = false,
        bytes = 0,
        bytesPerByte = 1;
      const parse = recParser((t, i, d) => {
        if (isOver) return;
        if (t === REC.HEAD) {
          const { crop, bits } = kvOf(dec.decode(d));
          isOver = !+(crop || 0);
          bytesPerByte = bits === "8" ? 2 : 1;
        }
        bytes += t === REC.IMAGE ? d.length * bytesPerByte : d.length;
        if (bytes > mostBytes) {
          isOver = true;
          td.msg({ ev: "lost", m: "reading it on would pass the limit of " + mostBytes + " bytes" });
        } else if (t === REC.ERROR) {
          isOver = true;
          td.msg({ ev: "cropsRead", parts, why: dec.decode(d) || SCAN_FAILED });
        } else td.msg({ recs: [{ t, i, n: 1, b: d.slice().buffer }] });
      });
      const file = await found[3].getFile();
      for (let at = 0; at < file.size && !isOver; at += STORED_CROPS_READ_BYTES)
        parse(new Uint8Array(await file.slice(at, at + STORED_CROPS_READ_BYTES).arrayBuffer()));
      td.msg({ ev: "cropsRead", parts });
      await td.done;
      return td;
    },
    receiveBeforeThePageFollows(o) {
      const td = byName.get(o.strip + "/" + o.name);
      const isReceived = td && td.options.id === o.id && td.options.boot === o.boot;
      if (!isReceived) SD.open(Object.assign({ isHeld: true }, o));
    },
    letThePageFollowTheRest() {
      for (const td of byName.values()) td.letThePageFollowOnceItsListenersAreOn();
    },
    isReceivedBeforeThePageFollows(strip, name) {
      const td = byName.get(strip + "/" + name);
      return !!td && !!td.heldUntilThePageFollows;
    },
    dropWhatThePageNeverFollowed() {
      for (const td of [...byName.values()]) if (td.heldUntilThePageFollows) SD.drop(td);
    },
    async whole(o, k = 0) {
      const td = SD.open(o);
      await td.done;
      const p = td.parts[k];
      return td.ok && p && p.raw ? { p, td } : { m: td.why || SD_TORN, td };
    },
    drop(td, why = "closed") {
      const was = td.retry;
      td.retry = null;
      td.fin(0, why);
      unlistAndEmpty(td);
      IO.postMessage({ op: "close", k: td.k });
      if (was && SD.onRetryStateChange) SD.onRetryStateChange(td);
    },
    endOnItsOwnSocketsLastWord(td, whyIfTheSocketHangs) {
      IO.postMessage({ op: "finish", k: td.k });
      const stopWaiting = clockAfter(A_FINISHING_SOCKET_ENDS_WITHIN_MS, () =>
        SD.drop(td, whyIfTheSocketHangs));
      td.done.then(() => {
        stopWaiting();
        const was = td.retry;
        td.retry = null;
        unlistAndEmpty(td);
        if (was && SD.onRetryStateChange) SD.onRetryStateChange(td);
      });
    },
    stop(td, why) {
      if (td.state === "done") return;
      td.retry = null;
      IO.postMessage({ op: "close", k: td.k });
      td.fin(0, why);
      if (SD.onRetryStateChange) SD.onRetryStateChange(td);
    },
    cancel(td) {
      if (td.state === "done") return;
      td.cancelled = 1;
      SD.stop(td, "cancelled");
    },
    pullTheRestNow: (td) => IO.postMessage({ op: "now", k: td.k }),
    onRetryStateChange: null,
    whyTheServerFailedTask: null,
    whenTheServerSaysTheTaskEnded: null,
    feed: (td, isFeeding) => IO.postMessage({ op: "feed", k: td.k, on: isFeeding ? 1 : 0 }),
    ret: (td, bytesInFolder) => IO.postMessage({ op: "ret", k: td.k, n: bytesInFolder }),
    remove: (strip, name) => IO.postMessage({ op: "rm", strip, name }),
    onspool: null,
    onSpoolHeldByOtherTab: null,
    onCalibration: null,
    spoolCapBytesOrNull: null,
    stripsDirectory: async () => (await navigator.storage.getDirectory()).getDirectoryHandle("strips"),
    async strips() {
      const strips = [];
      try {
        for await (const name of (await SD.stripsDirectory()).keys()) strips.push(decodeURIComponent(name));
      } catch (e) {
        if (e.name !== "NotFoundError") throw e;
      }
      return strips;
    },
    async removeStrip(strip) {
      for (const td of [...byName.values()]) if (td.options.strip === strip) SD.drop(td);
      await libRemoveOnceUnlocked(await SD.stripsDirectory(), encodeURIComponent(strip), { recursive: true });
    },
    async list(strip, isAFailureThrown = false) {
      const r = [];
      let dir;
      try {
        dir = await (await SD.stripsDirectory()).getDirectoryHandle(encodeURIComponent(strip));
      } catch (e) {
        if (isAFailureThrown && e.name !== "NotFoundError") throw e;
        return r;
      }
      for await (const [k, h] of dir.entries()) {
        const m = decodeURIComponent(k).match(SPOOL_NAME);
        if (m && h.kind === "file") r.push([m[1], +m[3], +m[2], h]);
      }
      return r;
    },
    async wholes(strip) {
      const r = [];
      for (const [name, id, boot, h] of await SD.list(strip))
        if (await endsWholeUnlessHeldOpen(h)) r.push([name, id, boot]);
      return r;
    },
  };
  return SD;
}
const SPOOL_LAST_END_MAX_BYTES = 128;
function endsWholeUnlessHeldOpen(handle) {
  return handle
    .getFile()
    .then(endsWhole)
    .catch(() => false);
}
async function endsWhole(f) {
  const b = new Uint8Array(await f.slice(Math.max(0, f.size - SPOOL_LAST_END_MAX_BYTES)).arrayBuffer());
  return ft("spoolEndsWhole", b);
}
var SD = typeof document === "undefined" ? (sdWorker(), null) : sdPage();
