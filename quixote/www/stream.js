// SPDX-License-Identifier: GPL-2.0-or-later
// A task's scan data, pulled from Sancho and kept in this browser: the box
// keeps none. The data socket (wss://<box>/api/data, Sancho's
// data_socket.h) carries a task's records, one binary message each:
// [u8 type][u32 index][u32 length][bytes] (little-endian; index one count
// over the whole task), from the first >= n once the page says "hello
// <token>" and "open <id> <n>"; each is appended to its task's OPFS file
// (strips/<strip>/<name>@<boot>.<id>.rec) and, once flushed, acked ("ack <id>
// <n>": those below n are safe here). A reload replays the file (a torn
// tail cut off) and goes on from its count: no record lost, none twice.
// Task ids start at 1 each time Sancho starts: the file names its run
// too (the snapshot's boot id).
// index.html loads it deferred; as a worker (new Worker("stream.js")) it
// is the file side: socket, parse, OPFS, acks. The page side (SD) hands
// each task's records to the review: per part (a HEADER starts one: crop=k
// a focus crop, else the window or preview) its .txt, .cal, .faul and
// image lines as they come.
// The file is the spool (one-scan-path spec, "The spool"), and this module
// its one owner: no other code opens, lists or removes one (SD.list,
// SD.wholes, SD.remove). In the browser a spool is owned by one run at a
// time, across tabs (the Web Locks API, "spool:<strip>/<name>": a
// reloaded page's old worker lets go as it dies; another tab's run once
// it ends, said meanwhile: "held"). A writer on
// the page (SD.feed) takes the window's image bytes in blocks of tab
// memory, filled straight from the socket while it keeps up, else read
// back from the file; its backlog (bytes spooled, not yet in the
// folder's writables) is bounded on disk, its acks held at the cap.
"use strict";
const REC = { HEAD: 1, CAL: 2, FAUL: 3, IMAGE: 4, END: 5, ERROR: 6 },
  // the page's word for a strip whose data another browser holds
  SD_MISSING = "scan data is on another browser: rescan",
  SD_TORN = "scan data incomplete in this browser: rescan",
  // the backlog's cap on disk: this, or half the free quota if less
  // (navigator.storage.estimate(), read at each task's start). At the
  // cap the acks wait: Sancho's ring fills, the scanner pauses
  SPOOL_MAX_BYTES = 2 * 1024 * 1024 * 1024,
  // the read-ahead in tab memory: SPOOL_BLOCKS blocks of an equal share
  // (half on a phone of 4 GB or less); with all of them on the page the
  // rest stays on disk
  SPOOL_RAM_BYTES = 256 * 1024 * 1024,
  SPOOL_BLOCKS = 4;

// records out of bytes as they come (any chunking): on(type, index, body,
// end) per whole record, body a view (into the chunk, or its own buffer
// when it spans chunks), end the bytes consumed through it
function recParser(on) {
  const hd = new Uint8Array(9);
  let hn = 0,
    body = null,
    bn = 0,
    t = 0,
    i = 0,
    tot = 0;
  return (c) => {
    let o = 0;
    while (o < c.length) {
      if (!body) {
        let v;
        if (!hn && c.length - o >= 9) {
          v = new DataView(c.buffer, c.byteOffset + o, 9);
          o += 9;
        } else {
          const k = Math.min(9 - hn, c.length - o);
          hd.set(c.subarray(o, o + k), hn);
          hn += k;
          o += k;
          if (hn < 9) break;
          hn = 0;
          v = new DataView(hd.buffer);
        }
        t = v.getUint8(0);
        i = v.getUint32(1, true);
        const n = v.getUint32(5, true);
        tot += 9;
        if (c.length - o >= n) {
          tot += n;
          on(t, i, c.subarray(o, o + n), tot);
          o += n;
          continue;
        }
        body = new Uint8Array(n);
        bn = 0;
      }
      const k = Math.min(body.length - bn, c.length - o);
      body.set(c.subarray(o, o + k), bn);
      bn += k;
      o += k;
      tot += k;
      if (bn === body.length) {
        const b = body;
        body = null;
        on(t, i, b, tot);
      }
    }
  };
}

// a spool's file name: <name>@<boot>.<task id>.rec (the name
// URI-encoded) -> [, name, boot, id]
const SPOOL_NAME = /^(.*)@(\d+)\.(\d+)\.rec$/;

// an END's text ("crop=K kept=N wanted=M") ends the task's data when K
// is 0: each scan sends its END, the focus crops (K > 0) before the
// window, which is the task's last scan
const END_DEC = new TextDecoder();
function lastEnd(b) {
  const m = END_DEC.decode(b).match(/^crop=(\d+)/);
  return !m || +m[1] === 0;
}

// ------------------------------------------------------------ the worker
function sdWorker() {
  // the retry policy's waits, the event loop's turn
  importScripts("retry.js", "clock.js");
  const runs = new Map(),
    // closed before their run began (queued behind the file's last run)
    dead = new Set(),
    // the runs of this worker on each file, queued or running
    mine = new Map(),
    // the tasks a writer on the page takes blocks of (SD.feed)
    feeds = new Set(),
    nm = (s) => encodeURIComponent(s);
  // fn run while the spool file f is this run's alone: one owner in the
  // browser (Web Locks: granted in the order asked, this tab's and the
  // others'). Owned by another tab now: said to task k's page ("held"),
  // then waited for. fn's end lets go
  const own = async (f, k, fn) => {
    const name = "spool:" + f,
      n = mine.get(f) || 0;
    mine.set(f, n + 1);
    try {
      if (!n && k) {
        const q = await navigator.locks.query();
        if (q.held.some((l) => l.name === name)) self.postMessage({ k, ev: "held" });
      }
      await navigator.locks.request(name, fn);
    } finally {
      const left = mine.get(f) - 1;
      if (left) mine.set(f, left);
      else mine.delete(f);
    }
  };
  // the data socket: one at a time in this tab (Sancho holds one per
  // controller, its ring one task's records): a pull waits its turn,
  // free() hands it on
  let turn = Promise.resolve();
  const takeTurn = () => {
      let free;
      const mine = new Promise((y) => (free = y)),
        before = turn;
      turn = before.then(() => mine);
      return before.then(() => free);
    },
    sockUrl = () =>
      (location.protocol === "https:" ? "wss://" : "ws://") + location.host + "/api/data";
  self.onmessage = (e) => {
    const m = e.data;
    if (m.op === "open") {
      // one run a file at a time: the sync handle is exclusive
      own(m.strip + "/" + m.name, m.k, () => run(m)).catch((e) => console.error(e));
    } else if (m.op === "close") {
      const o = runs.get(m.k);
      if (o) {
        o.stop = 1;
        if (o.ab) o.ab.abort();
        if (o.wake) o.wake();
        if (o.drained) o.drained();
      } else dead.add(m.k);
    } else if (m.op === "feed") {
      const o = runs.get(m.k);
      if (m.on) feeds.add(m.k);
      else feeds.delete(m.k);
      if (o) o.feed();
    } else if (m.op === "ret") {
      const o = runs.get(m.k);
      if (o) o.ret(m.n);
    } else if (m.op === "rm") {
      // a task's spool gone, once no run holds it
      own(m.strip + "/" + m.name, 0, () => rm(m)).catch(() => {});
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
    if (dead.delete(m.k)) return;
    const o = { stop: 0, ab: null, wake: null, feed: null, ret: null, ack: null, drained: null },
      k = m.k;
    runs.set(k, o);
    let h = null,
      ended = 0;
    // records to the page: lines of one type in a row (CAL, IMAGE)
    // joined into one buffer, moved (not copied) with the message
    let out = [],
      acc = null;
    const accEnd = () => {
        if (!acc) return;
        const b = new Uint8Array(acc.len);
        let at = 0;
        for (const p of acc.ps) {
          b.set(p, at);
          at += p.length;
        }
        out.push({ t: acc.t, i: acc.i, n: acc.ps.length, b: b.buffer });
        acc = null;
      },
      give = (t, i, d, at, sock) => {
        if (t === REC.IMAGE && win) img(at, d, sock);
        if (t === REC.CAL || t === REC.IMAGE) {
          if (acc && acc.t !== t) accEnd();
          if (!acc) acc = { t, i, ps: [], len: 0 };
          acc.ps.push(d);
          acc.len += d.length;
          if (acc.len >= 4 << 20) accEnd();
          return;
        }
        accEnd();
        out.push({ t, i, n: 1, b: d.slice().buffer });
        if (t === REC.HEAD) win = !+(END_DEC.decode(d).match(/^\s*crop\s*=\s*(\d+)/m) || [0, 0])[1];
        if ((t === REC.END && lastEnd(d)) || t === REC.ERROR) ended = 1;
      },
      send = () => {
        accEnd();
        if (!out.length) return;
        self.postMessage({ k, recs: out }, out.map((r) => r.b));
        out = [];
      },
      say = (ev, x) => (send(), self.postMessage(Object.assign({ k, ev }, x)));
    // the spool's side: win, in the window's part (crop 0); spooled, its
    // image bytes in the file; handed, those back from the page (in the
    // folder's writables); out, blocks on the page; segs, [at, length]s
    // in the file not yet in a block; live, the socket's bytes for the
    // next block (while nothing waits on disk); held: the acks wait
    let win = 0,
      spooled = 0,
      handed = 0,
      out2 = 0,
      segs = [],
      live = null,
      last = 0,
      held = 0,
      cap = SPOOL_MAX_BYTES,
      said = 0;
    const blk =
        (SPOOL_RAM_BYTES / SPOOL_BLOCKS) >> (navigator.deviceMemory && navigator.deviceMemory <= 4 ? 1 : 0),
      fed = () => feeds.has(k),
      backlog = () => (fed() ? spooled - handed : 0),
      // a block to the page (moved, not copied)
      post = (b) => {
        out2++;
        self.postMessage({ k, blk: b.buffer }, [b.buffer]);
      },
      flushLive = () => {
        if (!live) return;
        const b = new Uint8Array(live.len);
        let at = 0;
        for (const p of live.ps) {
          b.set(p, at);
          at += p.length;
        }
        live = null;
        post(b);
      },
      img = (at, d, sock) => {
        spooled += d.length;
        if (sock && fed() && !segs.length) {
          if (live && live.len + d.length > blk) flushLive();
          if (live || out2 < SPOOL_BLOCKS) {
            if (!live) live = { ps: [], len: 0 };
            live.ps.push(d);
            live.len += d.length;
            return;
          }
        }
        flushLive();
        segs.push([at, d.length]);
      },
      // the backlog to the page: every 200 ms at most, and when full
      // turns
      status = (now) => {
        if (!fed() || (!now && Date.now() - said < 200)) return;
        said = Date.now();
        self.postMessage({ k, ev: "spool", b: backlog(), cap, full: held });
      },
      // the window's last bytes in a block: said once
      lastWord = () => {
        if (!ended || last || !fed() || segs.length || live) return;
        last = 1;
        self.postMessage({ k, last: 1 });
      },
      // blocks read back from the file while a slot is free
      pump = () => {
        if (!fed() || !h) return;
        flushLive();
        while (segs.length && out2 < SPOOL_BLOCKS) {
          let n = 0,
            j = 0;
          while (j < segs.length && (!j || n + segs[j][1] <= blk)) n += segs[j++][1];
          const b = new Uint8Array(n);
          let at = 0;
          for (const [from, len] of segs.splice(0, j)) {
            h.read(b.subarray(at, at + len), { at: from });
            at += len;
          }
          post(b);
        }
        lastWord();
        if (o.drained && !segs.length) o.drained();
      };
    o.feed = () => {
      if (fed()) pump();
      else {
        // the writer gone: nothing held for it
        segs = [];
        live = null;
        if (o.drained) o.drained();
        if (held && o.ack) o.ack();
      }
    };
    o.ret = (n) => {
      out2--;
      handed += n;
      pump();
      status(0);
      if (held && backlog() < cap && o.ack) o.ack();
    };
    try {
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
      // another task's under the name (a redo): gone (best effort: a
      // tab still writing it holds it)
      for (const n of names)
        if (want && n !== want) await dir.removeEntry(n).catch(() => {});
        else have = n;
      if (!want && !have) return say("missing");
      const fh = await dir.getFileHandle(want || have, { create: true });
      // the handle is exclusive: this run owns the file (own), no other
      // holds one
      h = await fh.createSyncAccessHandle();
      // the file: its whole records replayed, a torn tail cut off
      const size = h.getSize();
      let good = 0,
        next = 0;
      const P = recParser((t, i, d, end) => {
        give(t, i, d, end - d.length, 0);
        good = end;
        next = i + 1;
      });
      let at = 0;
      while (at < size && !o.stop) {
        const b = new Uint8Array(Math.min(4 << 20, size - at));
        h.read(b, { at });
        at += b.length;
        P(b);
        send();
      }
      if (o.stop) return say("close", { ended });
      if (good < size) h.truncate(good);
      h.flush();
      // the cap, from the free quota now (m.cap: the tests')
      const est = await navigator.storage.estimate().catch(() => null);
      if (est && est.quota) cap = Math.min(cap, (est.quota - (est.usage || 0)) / 2);
      if (m.cap) cap = m.cap;
      pump();
      // the rest from the box over the data socket (one at a time in
      // this tab: takeTurn): hello, open from next, each record written
      // as it comes; once the messages in hand are written (one turn of
      // the event loop) flushed and acked ("ack <id> <n>"). Sancho's
      // ring holds 256 KB unacked, as few as 5 wide lines
      let gap = 0;
      // one socket's life; resolves {code, why, got} once it closed
      const pull = () =>
        new Promise((done) => {
          const s = new WebSocket(sockUrl());
          let got = 0,
            turnT = 0;
          s.binaryType = "arraybuffer";
          // the turn's records flushed, then acked; not while the backlog
          // is at its cap (held: the writer's return acks them)
          const settle = () => {
            turnT = 0;
            h.flush();
            const full = backlog() >= cap;
            if (s.readyState === WebSocket.OPEN) {
              if (!full) s.send("ack " + m.id + " " + next);
              // the task's last record written and acked, or a gap:
              // this socket is done
              if (gap || (ended && !full)) s.close(1000);
            }
            send();
            pump();
            if (full !== !!held) {
              held = full ? 1 : 0;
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
            if (v.length < 9) return;
            const dv = new DataView(e.data),
              t = dv.getUint8(0),
              i = dv.getUint32(1, true),
              n = dv.getUint32(5, true);
            if (i < next || v.length !== 9 + n) return;
            // records the box no longer holds (acked by another page):
            // this copy cannot be whole
            if (i > next) gap = 1;
            else {
              h.write(v, { at: good });
              good += v.length;
              next = i + 1;
              got++;
              give(t, i, v.subarray(9), good - n, 1);
            }
            if (!turnT) turnT = nextTurn(settle);
          };
          // its end, once: closed, or let go (the close handshake not
          // waited for: the file's handle is free at once, for the page
          // that took over)
          const end = (code, why) => {
            if (turnT) {
              turnT();
              settle();
            }
            s.onmessage = s.onclose = null;
            o.ab = null;
            o.ack = null;
            done({ code, why, got });
          };
          o.ab = { abort: () => (s.close(1000), end(1000, "closed")) };
          s.onclose = (e) => end(e.code, e.reason || "closed (" + e.code + ")");
        });
      if (!ended && m.live && m.id) {
        // a broken data socket tried again after the page's waits
        // (retry.js, sent with the open); records coming start them
        // over. Closed 4410 (gone): final
        const waits = m.retry,
          free = await takeTurn();
        try {
          for (let tries = 0; !o.stop && !ended; ) {
            const r = await pull();
            if (o.stop || ended) break;
            if (gap) {
              say("gone", { gap: next });
              break;
            }
            // refused for good (its records gone: 4410); any other
            // close is tried again
            if (r.code === 4410) {
              say("gone", { status: r.code - 4000 });
              break;
            }
            // records came: the waits start over
            if (r.got) {
              if (tries) say("resumed");
              tries = 0;
            }
            // every wait gone through: given up (said; the box keeps
            // the task, a reload goes on)
            if (tries >= waits.length) {
              say("lost", {
                out: 1,
                m: "data stream lost at " + (good / 1048576).toFixed(0) + " MB after " +
                  tries + " retries: " + r.why,
              });
              break;
            }
            const w = retryPause(tries, waits);
            tries++;
            say("retry", { n: tries, of: waits.length, ms: retryWaitMs(tries - 1, waits), why: r.why });
            o.wake = w.wake;
            await w.p;
            o.wake = null;
          }
        } finally {
          free();
        }
      }
      if (!o.stop) say("close", { ended });
      // a writer still taking blocks: the file held until every byte
      // is in one (or the writer gone)
      if (fed() && !o.stop && h) {
        await new Promise((y) => {
          o.drained = y;
          pump();
        });
        o.drained = null;
      }
      // nothing came: no file left (a later open says it is missing)
      if (!good) {
        h.close();
        h = null;
        await dir.removeEntry(want || have).catch(() => {});
      }
    } catch (e) {
      say("err", { m: String((e && e.message) || e) });
    } finally {
      if (h) h.close();
      runs.delete(k);
    }
  }
}

// --------------------------------------------------------------- the page
// SD.open({strip, name, id, boot, live, keep}) -> the task's data (one per
// strip and name: opened again, the same; id 0: the file only; boot: the
// run the task id belongs to (the snapshot's); keep false: the window's
// lines not held here, crops always; opened again with keep once done:
// read anew); td.on(f) gets its
// events in order (those before replayed): {ev: "head", p}, {ev: "lines",
// p, b, n} (n lines in b: the page's to move), {ev: "end"} or {ev: "fail",
// m}; with SD.feed on, also {ev: "blk", b} (the window's image bytes,
// whole lines, oldest first: SD.ret(td, b.length) once they are in the
// folder) and {ev: "blkEnd"} after the last (these go on past "end");
// td.spool {b, cap, full} the backlog; td.part(k) the part (k 0 the window) once whole, else null;
// td.done true once END came; td.end the last END's text ("crop=0 kept=N
// wanted=M[ holder_code=770C]", the preview's barcode), "" before it. A
// part: {crop, head (its .txt), kv, lines,
// cal(), faul, raw, n, len, table, offs}
// (table: an 8-bit part's decode table, else null; offs: its dark
// offsets R, G, B from its CAL lines, set at its first IMAGE; raw is
// always 16-bit)
function sdPage() {
  const IO = new Worker("stream.js"),
    byName = new Map(),
    byK = new Map(),
    dec = new TextDecoder();
  let kn = 0;
  // the stream encodings' decode tables (a HEADER's encoding=), from the
  // engine: libft's ft_companding, the table Sancho encodes with. Every
  // message waits for them; then's on one promise run in the order they
  // were added, so the records keep their order
  const tables = {},
    tablesReady = ft("decodeTable", "sqrt1")
      .then((b) => (tables.sqrt1 = new Uint16Array(b.buffer, b.byteOffset, 256)))
      .catch((e) => console.error("decode table sqrt1: " + e.message));
  IO.onmessage = (e) =>
    tablesReady.then(() => {
      const td = byK.get(e.data.k);
      if (td) td.msg(e.data);
    });
  // an 8-bit image chunk (HEADER bits=8) back to 16-bit samples, as the
  // scanner sent them (a Uint16Array is little-endian in every browser):
  // its channel's dark offset + the table's sample. A record holds whole
  // lines of px x R, G, B, so sample i is channel i % 3
  const widen = (b, table, offs) => {
    const o = new Uint16Array(b.length);
    for (let i = 0, c = 0; i < b.length; i++, c = c === 2 ? 0 : c + 1)
      o[i] = Math.min(65535, offs[c] + table[b[i]]);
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
  class TD {
    constructor(o) {
      this.o = o;
      this.k = ++kn;
      this.parts = {};
      this.p = null;
      this.ls = [];
      this.q = Promise.resolve();
      this.state = "open";
      this.ok = 0;
      this.why = "";
      this.waits = [];
      // the task's last END record's text (its whole scan's), "" before
      this.end = "";
      // a retry under way ({n, of, ms, why, at}), else null; out: every
      // retry failed; cancelled: SD.cancel
      this.retry = null;
      this.out = 0;
      this.cancelled = 0;
      this.done = new Promise((y) => (this.y = y));
      // messages held while a part's dark offsets come from the engine
      // (replayed in order after), else null
      this.hold = null;
    }
    emit(ev) {
      for (const f of this.ls) this.q = this.q.then(() => f(ev)).catch((e) =>
        console.error(e));
    }
    // a listener; what came before replayed to it first
    on(f) {
      this.ls.push(f);
      for (const k of Object.keys(this.parts)) {
        const p = this.parts[k];
        this.q = this.q.then(() => f({ ev: "head", p }));
        if (p.n && p.raw) {
          const b = p.raw.slice(0, p.n * p.len);
          this.q = this.q.then(() => f({ ev: "lines", p, b, n: p.n }));
        }
      }
      if (this.state === "done") {
        const ev = this.ok ? { ev: "end" } : { ev: "fail", m: this.why };
        this.q = this.q.then(() => f(ev));
      }
      this.q = this.q.catch((e) => console.error(e));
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
      if (p.raw) p.raw = p.raw.subarray(0, p.n * p.len);
      this.waits = this.waits.filter(([k, y]) => (k === p.crop ? (y(p), 0) : 1));
    }
    msg(d) {
      // the writer's blocks and backlog go on past the data's end
      const feed = d.blk || d.last || d.ev === "spool";
      if (this.state === "done" && !feed) return;
      if (this.hold) return void this.hold.push(d);
      if (d.blk) this.emit({ ev: "blk", b: new Uint8Array(d.blk) });
      else if (d.last) this.emit({ ev: "blkEnd" });
      else if (d.ev === "spool") {
        this.spool = { b: d.b, cap: d.cap, full: d.full };
        if (SD.onspool) SD.onspool(this);
      } else if (d.recs) {
        for (let i = 0; i < d.recs.length; i++) {
          // a record that waits on the engine: it and all after held
          const wait = this.rec(d.recs[i]);
          if (!wait) continue;
          this.hold = [{ recs: d.recs.slice(i) }];
          wait.then(() => {
            const h = this.hold;
            this.hold = null;
            for (const x of h) this.msg(x);
          });
          return;
        }
      } else if (d.ev === "missing") this.fin(0, SD_MISSING);
      else if (d.ev === "gone")
        this.fin(0, Object.keys(this.parts).length ? SD_TORN : SD_MISSING);
      else if (d.ev === "err") this.fin(0, "scan data: " + d.m);
      else if (d.ev === "held") {
        if (SD.onheld) SD.onheld(this);
      }
      else if (d.ev === "retry") {
        this.retry = { n: d.n, of: d.of, ms: d.ms, why: d.why, at: Date.now() };
        if (SD.onretry) SD.onretry(this);
      } else if (d.ev === "resumed") {
        this.retry = null;
        if (SD.onretry) SD.onretry(this);
      } else if (d.ev === "lost") {
        // every retry gone through: said; the box keeps the task (a
        // reload goes on from the spool)
        if (d.out) this.out = 1;
        this.retry = null;
        this.fin(0, d.m);
        if (SD.onretry) SD.onretry(this);
      }
      else if (d.ev === "close") this.fin(0, SD_TORN);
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
            n: 0,
            len: 0,
            whole: 0,
            table: null,
            offs: null,
          };
        // an 8-bit part (bits=8: the preview) needs its decode table; no
        // bits= (a file from before) or bits=16 is as it came
        if (kv.bits === "8") {
          p.table = tables[kv.encoding] || null;
          if (!p.table)
            return this.fin(0, "scan data: no decoder for encoding=" + kv.encoding);
        } else if (kv.bits && kv.bits !== "16")
          return this.fin(0, "scan data: bits=" + kv.bits);
        // a crop with no calibration of its own (cal_from=n: a focus
        // search calibrates once, spec 2026-11-25 Part B): crop n's, which
        // came whole before it
        const from = +(kv.cal_from || 0);
        if (from) {
          const parts = this.parts;
          p.cal = () => (parts[from] ? parts[from].cal() : null);
        }
        if (this.p) this.seal(this.p);
        this.parts[p.crop] = p;
        this.p = p;
        this.emit({ ev: "head", p });
        return;
      }
      if (r.t === REC.END) {
        this.end = dec.decode(b);
        // a focus crop's end: its part whole, more scans to come
        if (!lastEnd(b)) {
          if (this.p) this.seal(this.p);
          return;
        }
        for (const k of Object.keys(this.parts)) this.seal(this.parts[k]);
        return this.fin(1, "");
      }
      if (r.t === REC.ERROR) return this.fin(0, dec.decode(b) || "scan failed");
      const p = this.p;
      if (!p) return;
      if (r.t === REC.CAL) {
        p.calb.push(b);
        p.calc = null;
      } else if (r.t === REC.FAUL) p.faul = b;
      else if (r.t === REC.IMAGE) {
        // an 8-bit part's first IMAGE: its CAL lines (all came before)
        // give the dark offsets first; this record waits for them
        if (p.table && !p.offs) return this.offsetsOf(p);
        // 8-bit lines widened first: from here on every line is 16-bit
        const img = p.table ? widen(b, p.table, p.offs) : b,
          len = img.length / r.n,
          need = (p.n + r.n) * len;
        p.len = len;
        // a window not kept here (keep false): counted and passed on
        if (!this.o.keep && !p.crop) {
          p.n += r.n;
          this.emit({ ev: "lines", p, b: img, n: r.n });
          if (p.lines && p.n >= p.lines) this.seal(p);
          return;
        }
        // the part's raw, sized by its header's lines (grown past them)
        if (!p.raw || p.raw.length < need) {
          const g = new Uint8Array(Math.max(need, p.lines * len, p.raw ? p.raw.length * 2 : 0));
          if (p.raw) g.set(p.raw.subarray(0, p.n * len));
          p.raw = g;
        }
        p.raw.set(img, p.n * len);
        p.n += r.n;
        this.emit({ ev: "lines", p, b: img, n: r.n });
        if (p.lines && p.n >= p.lines) this.seal(p);
      }
    }
    // an 8-bit part's dark offsets from its CAL lines (the engine's,
    // libft's ft_companding_dark, as Sancho encodes with them) -> a
    // promise, settled once p.offs is set or the data failed
    offsetsOf(p) {
      const cal = p.cal() || new Uint8Array(0);
      return ft("darkOffsets", cal, +(p.kv.px || 0) * 3)
        .then((b) => (p.offs = new Uint16Array(b.buffer, b.byteOffset, 3)))
        .catch((e) => this.fin(0, "scan data: dark offsets: " + e.message));
    }
    fin(ok, why) {
      if (this.state === "done") return;
      this.state = "done";
      this.ok = ok;
      this.why = why;
      for (const [, y] of this.waits) y(null);
      this.waits = [];
      this.emit(ok ? { ev: "end" } : { ev: "fail", m: why });
      this.q = this.q.then(() => this.y(!!ok));
    }
  }
  const SD = {
    open(o) {
      const key = o.strip + "/" + o.name,
        id = o.id || 0,
        boot = o.boot || 0,
        live = !!(o.live && id && tok);
      const ex = byName.get(key);
      // the same task's data again (a replay ended whole serves any id);
      // a failed one, or another task under the name (a redo), anew
      const keep = o.keep !== false;
      if (ex) {
        const fail = ex.state === "done" && !ex.ok,
          // a window's data not kept, wanted whole: read anew from the
          // file (behind the writer still on it)
          anew = keep && !ex.o.keep && ex.state === "done";
        const same = ex.o.id === id && ex.o.boot === boot;
        if (!fail && !anew && (!id || same || (ex.ok && !ex.o.id))) return ex;
        if (anew) byName.delete(key);
        else SD.drop(ex);
      }
      const td = new TD({ strip: o.strip, name: o.name, id, boot, live, keep });
      byName.set(key, td);
      byK.set(td.k, td);
      IO.postMessage({ op: "open", k: td.k, strip: o.strip, name: o.name, id, boot, live, tok,
        retry: RETRY.waitsMs, cap: SD.spoolCap });
      return td;
    },
    // the part k of a task's data, whole (its file; with id the box's rest
    // too): {p} or {m: why not}
    async whole(o, k = 0) {
      const td = SD.open(o);
      await td.done;
      const p = td.parts[k];
      return td.ok && p && p.raw ? { p, td } : { m: td.why || SD_TORN, td };
    },
    // let go: its pull stopped (the file stays), waiting parts null
    drop(td) {
      const was = td.retry;
      td.retry = null;
      td.fin(0, "closed");
      const key = td.o.strip + "/" + td.o.name;
      if (byName.get(key) === td) byName.delete(key);
      byK.delete(td.k);
      td.parts = {};
      td.ls = [];
      IO.postMessage({ op: "close", k: td.k });
      if (was && SD.onretry) SD.onretry(td);
    },
    // a retrying pull given up (the page's Cancel): stopped, said
    cancel(td) {
      if (td.state === "done") return;
      td.cancelled = 1;
      td.retry = null;
      IO.postMessage({ op: "close", k: td.k });
      td.fin(0, "data stream cancelled");
      if (SD.onretry) SD.onretry(td);
    },
    // onretry(td): a pull's retry state changed (td.retry, td.out,
    // td.cancelled); the page's to set
    onretry: null,
    // a writer takes the window's bytes in blocks (on), or no more
    feed: (td, on) => IO.postMessage({ op: "feed", k: td.k, on: on ? 1 : 0 }),
    // a block's n bytes in the folder's writables: its slot free
    ret: (td, n) => IO.postMessage({ op: "ret", k: td.k, n }),
    // a task's spool (its file here) removed, once no run holds it
    remove: (strip, name) => IO.postMessage({ op: "rm", strip, name }),
    // onspool(td): td.spool changed; the page's to set
    onspool: null,
    // onheld(td): td's spool is another tab's now, its run waits for it
    // to let go; the page's to set
    onheld: null,
    // the backlog's cap in bytes for pulls opened from now on; null:
    // the worker's (the tests make it small)
    spoolCap: null,
    get: (strip, name) => byName.get(strip + "/" + name) || null,
    // a strip's spools -> [[name, task id, boot, handle]]; none (no
    // folder): []
    async list(strip) {
      const r = [];
      let dir;
      try {
        dir = await (await (await navigator.storage.getDirectory()).getDirectoryHandle("strips"))
          .getDirectoryHandle(encodeURIComponent(strip));
      } catch (e) {
        return r;
      }
      for await (const [k, h] of dir.entries()) {
        const m = decodeURIComponent(k).match(SPOOL_NAME);
        if (m && h.kind === "file") r.push([m[1], +m[3], +m[2], h]);
      }
      return r;
    },
    // a strip's spools whose task's data ended whole: their last record
    // the END of crop 0 (the window, or the preview, scanned to its end:
    // Sancho sends it for a whole scan only) -> [[name, task id, boot]];
    // none (no folder): []. A spool the worker holds open is not read (its
    // task's data still comes)
    async wholes(strip) {
      const r = [];
      for (const [name, id, boot, h] of await SD.list(strip))
        try {
          if (await endsWhole(await h.getFile())) r.push([name, id, boot]);
        } catch (e) {}
      return r;
    },
  };
  return SD;
}
// a spool file whose last record is its task's END of crop 0, read from
// its tail only: a record is [u8 type][u32 index][u32 length][bytes] and
// an END is short text ("crop=0 kept=N wanted=M"), so the one that ends
// the file starts in its last END_TAIL bytes
const END_TAIL = 128;
async function endsWhole(f) {
  const b = new Uint8Array(await f.slice(Math.max(0, f.size - END_TAIL)).arrayBuffer()),
    v = new DataView(b.buffer);
  for (let o = 0; o + 9 <= b.length; o++)
    if (b[o] === REC.END && v.getUint32(o + 5, true) === b.length - o - 9)
      return /^crop=0\b/.test(END_DEC.decode(b.subarray(o + 9)));
  return false;
}
var SD = typeof document === "undefined" ? (sdWorker(), null) : sdPage();
