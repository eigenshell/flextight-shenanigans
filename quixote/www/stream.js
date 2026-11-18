// SPDX-License-Identifier: GPL-2.0-or-later
// A task's scan data, pulled from Sancho and kept in this browser: the box
// keeps none. The data socket (wss://<box>/api/data, Sancho's
// data_socket.h) carries a task's records, one binary message each:
// [u8 type][u32 index][u32 length][bytes] (little-endian; index one count
// over the whole task), from the first >= n once the page says "hello
// <token>" and "open <id> <n>"; each is appended to its task's OPFS file
// (strips/<strip>/<name>@<id>.rec) and, once flushed, acked ("ack <id>
// <n>": those below n are safe here). A reload replays the file (a torn
// tail cut off) and goes on from its count: no record lost, none twice.
// index.html loads it deferred; as a worker (new Worker("stream.js")) it
// is the file side: socket, parse, OPFS, acks. The page side (SD) hands
// each task's records to the review: per part (a HEADER starts one: crop=k
// a focus crop, else the window or preview) its .txt, .cal, .faul and
// image lines as they come.
"use strict";
const REC = { HEAD: 1, CAL: 2, FAUL: 3, IMAGE: 4, END: 5, ERROR: 6 },
  // the page's word for a strip whose data another browser holds
  SD_MISSING = "scan data is on another browser: rescan",
  SD_TORN = "scan data incomplete in this browser: rescan",
  // a broken data socket tried again after these waits (about 9 min,
  // under Sancho's SC_DATA_READER_TIMEOUT_MS of 11); records coming start
  // them over. Closed 4409 (archive) or 4410 (gone): final
  SD_RETRY_MS = [1e3, 2e3, 5e3, 1e4, 2e4, 3e4, 6e4, 6e4, 12e4, 24e4];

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
  const runs = new Map(),
    // closed before their run began (queued behind the file's last run)
    dead = new Set(),
    locks = new Map(),
    sleep = (ms) => new Promise((y) => setTimeout(y, ms)),
    nm = (s) => encodeURIComponent(s);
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
      const f = m.strip + "/" + m.name,
        p = (locks.get(f) || Promise.resolve()).then(() => run(m));
      locks.set(f, p);
    } else if (m.op === "close") {
      const o = runs.get(m.k);
      if (o) {
        o.stop = 1;
        if (o.ab) o.ab.abort();
        if (o.wake) o.wake();
      } else dead.add(m.k);
    }
  };
  async function run(m) {
    if (dead.delete(m.k)) return;
    const o = { stop: 0, ab: null, wake: null },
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
      give = (t, i, d) => {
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
        if ((t === REC.END && lastEnd(d)) || t === REC.ERROR) ended = 1;
      },
      send = () => {
        accEnd();
        if (!out.length) return;
        self.postMessage({ k, recs: out }, out.map((r) => r.b));
        out = [];
      },
      say = (ev, x) => (send(), self.postMessage(Object.assign({ k, ev }, x)));
    try {
      const root = await navigator.storage.getDirectory(),
        dir = await (
          await root.getDirectoryHandle("strips", { create: true })
        ).getDirectoryHandle(nm(m.strip), { create: true }),
        pre = nm(m.name) + "@",
        want = m.id ? pre + m.id + ".rec" : "",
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
      // the handle is exclusive: a reloaded page's old worker may still
      // hold it a moment
      for (let i = 0; !h; i++)
        try {
          h = await fh.createSyncAccessHandle();
        } catch (e) {
          if (i >= 30 || o.stop) throw e;
          await sleep(100);
        }
      // the file: its whole records replayed, a torn tail cut off
      const size = h.getSize();
      let good = 0,
        next = 0;
      const P = recParser((t, i, d, end) => {
        give(t, i, d);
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
          const settle = () => {
            turnT = 0;
            h.flush();
            if (s.readyState === WebSocket.OPEN) {
              s.send("ack " + m.id + " " + next);
              // the task's last record written and acked, or a gap:
              // this socket is done
              if (ended || gap) s.close(1000);
            }
            send();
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
              give(t, i, v.subarray(9));
            }
            if (!turnT) turnT = setTimeout(settle, 0);
          };
          // its end, once: closed, or let go (the close handshake not
          // waited for: the file's handle is free at once, for the page
          // that took over)
          const end = (code, why) => {
            if (turnT) {
              clearTimeout(turnT);
              settle();
            }
            s.onmessage = s.onclose = null;
            o.ab = null;
            done({ code, why, got });
          };
          o.ab = { abort: () => (s.close(1000), end(1000, "closed")) };
          s.onclose = (e) => end(e.code, e.reason || "closed (" + e.code + ")");
        });
      if (!ended && m.live && m.id) {
        const waits = m.retry || SD_RETRY_MS,
          free = await takeTurn();
        try {
          for (let tries = 0; !o.stop && !ended; ) {
            const r = await pull();
            if (o.stop || ended) break;
            if (gap) {
              say("gone", { gap: next });
              break;
            }
            // refused for good (its records gone: 4410; no stream for
            // its kind: 4409); any other close is tried again
            if (r.code === 4409 || r.code === 4410) {
              say("gone", { status: r.code - 4000 });
              break;
            }
            // records came: the waits start over
            if (r.got) {
              if (tries) say("resumed");
              tries = 0;
            }
            // every wait gone through: given up (said; the page stops
            // the task)
            if (tries >= waits.length) {
              say("lost", {
                out: 1,
                m: "data stream lost at " + (good / 1048576).toFixed(0) + " MB after " +
                  tries + " retries: " + r.why,
              });
              break;
            }
            const ms = waits[tries++];
            say("retry", { n: tries, of: waits.length, ms, why: r.why });
            await new Promise((y) => {
              o.wake = y;
              setTimeout(y, ms);
            });
            o.wake = null;
          }
        } finally {
          free();
        }
      }
      if (!o.stop) say("close", { ended });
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
// SD.open({strip, name, id, live, keep}) -> the task's data (one per strip
// and name: opened again, the same; id 0: the file only; keep false: the
// window's lines not held here, crops always); td.on(f) gets its
// events in order (those before replayed): {ev: "head", p}, {ev: "lines",
// p, b, n} (n lines in b: the page's to move), {ev: "end"} or {ev: "fail",
// m}; td.part(k) the part (k 0 the window) once whole, else null;
// td.done true once END came. A part: {crop, head (its .txt), kv, lines,
// cal(), faul, raw, n, len}
function sdPage() {
  const IO = new Worker("stream.js"),
    byName = new Map(),
    byK = new Map(),
    dec = new TextDecoder();
  let kn = 0;
  IO.onmessage = (e) => {
    const td = byK.get(e.data.k);
    if (td) td.msg(e.data);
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
      // a retry under way ({n, of, ms, why, at}), else null; out: every
      // retry failed; cancelled: SD.cancel
      this.retry = null;
      this.out = 0;
      this.cancelled = 0;
      this.done = new Promise((y) => (this.y = y));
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
      if (this.state === "done") return;
      if (d.recs) for (const r of d.recs) this.rec(r);
      else if (d.ev === "missing") this.fin(0, SD_MISSING);
      else if (d.ev === "gone")
        this.fin(0, Object.keys(this.parts).length ? SD_TORN : SD_MISSING);
      else if (d.ev === "err") this.fin(0, "scan data: " + d.m);
      else if (d.ev === "retry") {
        this.retry = { n: d.n, of: d.of, ms: d.ms, why: d.why, at: Date.now() };
        if (SD.onretry) SD.onretry(this);
      } else if (d.ev === "resumed") {
        this.retry = null;
        if (SD.onretry) SD.onretry(this);
      } else if (d.ev === "lost") {
        this.lost = 1;
        // every retry gone through: the task is the page's to stop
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
          };
        if (this.p) this.seal(this.p);
        this.parts[p.crop] = p;
        this.p = p;
        this.emit({ ev: "head", p });
        return;
      }
      if (r.t === REC.END) {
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
        const len = b.length / r.n,
          need = (p.n + r.n) * len;
        p.len = len;
        // a window nobody here reads (keep false): counted, not kept
        if (!this.o.keep && !p.crop) {
          p.n += r.n;
          if (p.lines && p.n >= p.lines) this.seal(p);
          return;
        }
        // the part's raw, sized by its header's lines (grown past them)
        if (!p.raw || p.raw.length < need) {
          const g = new Uint8Array(Math.max(need, p.lines * len, p.raw ? p.raw.length * 2 : 0));
          if (p.raw) g.set(p.raw.subarray(0, p.n * len));
          p.raw = g;
        }
        p.raw.set(b, p.n * len);
        p.n += r.n;
        this.emit({ ev: "lines", p, b, n: r.n });
        if (p.lines && p.n >= p.lines) this.seal(p);
      }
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
        live = !!(o.live && id && tok);
      const ex = byName.get(key);
      // the same task's data again (a replay ended whole serves any id);
      // a failed one, or another task under the name (a redo), anew
      if (ex) {
        const fail = ex.state === "done" && !ex.ok;
        if (!fail && (!id || ex.o.id === id || (ex.ok && !ex.o.id))) return ex;
        SD.drop(ex);
      }
      const td = new TD({ strip: o.strip, name: o.name, id, live, keep: o.keep !== false });
      byName.set(key, td);
      byK.set(td.k, td);
      IO.postMessage({ op: "open", k: td.k, strip: o.strip, name: o.name, id, live, tok,
        retry: SD.retryMs });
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
    // a retrying pull given up (the page's Cancel): stopped, said lost
    cancel(td) {
      if (td.state === "done") return;
      td.cancelled = 1;
      td.lost = 1;
      td.retry = null;
      IO.postMessage({ op: "close", k: td.k });
      td.fin(0, "data stream cancelled");
      if (SD.onretry) SD.onretry(td);
    },
    // onretry(td): a pull's retry state changed (td.retry, td.out,
    // td.cancelled); the page's to set
    onretry: null,
    // the retry waits (ms) for pulls opened from now on; null:
    // SD_RETRY_MS (the tests shorten them)
    retryMs: null,
    get: (strip, name) => byName.get(strip + "/" + name) || null,
  };
  return SD;
}
var SD = typeof document === "undefined" ? (sdWorker(), null) : sdPage();
