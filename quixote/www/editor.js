// SPDX-License-Identifier: GPL-2.0-or-later
// The library's editor (#lib, a frame's Edit in viewer.js): a frame's
// recipe changed while its print is watched, then rendered. The frame's
// DNG is read once into the engine, smaller (ftweb.js lookBegin and
// lookRows: boxes averaged to ED_EDGE px on its long side; never the
// whole frame in memory), and with dust removal the same rows go
// through dust.js at the DNG's own resolution, as its JPEG takes them,
// into a second copy: the print shows the dust removed; Before / after
// puts the frame as scanned beside it. The print is the render's (the
// strip's balance, the film, the paper, the frame's clicks and turn:
// lookPrint), printed again at each change. Every change is kept in
// scan.json at once (the film and paper for the whole scan; the clicks,
// the turn, the dust removal and the noise reduction for the frame);
// its JPEG is "out of date" until Render (viewer.js vwRender). The
// noise reduction shows in the JPEG only (at 1:1; the look is too small
// for it). The keys are the review's preset's (review.js KEYMAPS).
// index.html loads this deferred, after viewer.js.
"use strict";

// the look's long side at most (px); the DNG's rows per band read
const ED_EDGE = 2048,
  ED_BAND_ROWS = 256;
const ED_CSS = `#ed .ed-work{display:grid;grid-template-columns:minmax(0,1fr) 340px;grid-template-rows:auto minmax(0,1fr);gap:10px 24px;height:calc(100dvh - var(--top,0px) - 14px);min-height:480px}
#ed .ed-top{grid-area:1/1;margin:0;flex-wrap:nowrap}#ed-say{flex:1;min-width:0}
#ed-bed{grid-area:2/1;min-height:0;background:var(--bed);border:var(--b);box-shadow:var(--s);display:flex;align-items:center;justify-content:center;gap:8px;overflow:hidden}
#lib #ed-bed figure{margin:0;border:0;background:none;display:flex;flex-direction:column;align-items:center;gap:4px}#lib #ed-bed figcaption{padding:0;color:var(--paper);font-size:11px;text-transform:uppercase}
#ed-bed canvas{display:block;flex:none}
#ed aside{grid-area:1/2/3/3;align-self:start;max-height:100%;display:flex;flex-direction:column;padding:30px 10px 10px 14px;box-shadow:8px 8px 0 var(--blue);margin:0}
#ed .pan{overflow:auto;min-height:0;padding:0 4px 6px 0}#ed aside .row{margin-top:8px;gap:4px 14px}
#ed .ed-n{display:flex;align-items:end;gap:12px;border-bottom:3px dashed #0003;padding-bottom:6px}#ed-no{font:900 56px/.9 var(--d)}
#ed .k{display:grid;grid-template-columns:22px 3em 1fr 40px 40px;gap:8px;align-items:center;padding:3px 0;border-bottom:3px dashed #0002}
#ed .k i{font:900 22px var(--d)}#ed .k button{padding:0}#ed aside :is(button,select){min-height:36px}#ed aside label{min-height:30px;border:0;gap:6px}
#ed kbd{font:700 10px var(--m);background:var(--yel);color:var(--ink);border:2px solid var(--ink);padding:0 3px;margin-right:3px;white-space:nowrap;text-transform:none}
#ed .acts{display:grid;grid-template-columns:1fr 2fr 1fr}#ed-render{background:var(--yel)}
#lib.editing>:not(#ed){display:none}
@media (max-width:700px){#ed .ed-work{display:block;height:auto}#ed .ed-top{flex-wrap:wrap}#ed-bed{height:60vh;margin:10px 0 20px}#ed aside{max-height:none}#ed .pan{overflow:visible}}`;
const ED_HTML = `<div class="ed-work" id="ed-work">
<div class="row ed-top"><b id="ed-title"></b><span class="note" id="ed-say" role="status"></span><button id="ed-close">Close<kbd></kbd></button></div>
<div id="ed-bed"><figure id="ed-fb" hidden><canvas id="ed-b" width="0" height="0"></canvas><figcaption>as scanned</figcaption></figure><figure><canvas id="ed-a" width="0" height="0"></canvas><figcaption id="ed-ca"></figcaption></figure></div>
<aside><h2><em id="ed-tab">—</em>Edit</h2><div class="pan">
<div class="ed-n"><b id="ed-no">—</b><span id="ed-st" class="vw-st"></span></div>
<div class="row"><select id="ed-film" aria-label="Film" title="the film stock the whole scan prints as"></select><select id="ed-paper" aria-label="Paper" title="the paper the whole scan prints on"></select></div>
<div id="ed-keys"></div>
<div class="row"><button id="ed-tl" title="turn left">↺<kbd></kbd></button><button id="ed-tr" title="turn right">↻<kbd></kbd></button><button id="ed-cmp" aria-pressed="false" title="the frame as scanned beside it with the dust off">Before / after</button></div>
<div class="row"><label class="note"><input type="checkbox" id="ed-dust"> Dust removal</label><label class="note"><input type="checkbox" id="ed-nr"> Noise reduction</label></div>
<div class="row acts"><button id="ed-prev" aria-label="previous frame">‹<kbd></kbd></button><button id="ed-render">Render</button><button id="ed-next" aria-label="next frame">›<kbd></kbd></button></div>
<p class="note" id="ed-note"></p></div></aside></div>`;

// the open frame: id, n, g (its open: an older one's steps stop), s
// (scan.json as read, kept as edited), f (its frame in s), raw (the
// DNG's File), b (the look's layout: lookBegin's), ready (copy 0 in),
// dust ("" none, "busy", "ok", or why not), cmp (Before / after);
// null: none open
let ed = null,
  edGen = 0;

// the editor built once into #lib (viewer.js's screen)
function edBuild() {
  if ($("ed")) return;
  const st_ = document.createElement("style");
  st_.textContent = ED_CSS;
  document.head.append(st_);
  const d = document.createElement("div");
  d.id = "ed";
  d.hidden = true;
  d.innerHTML = ED_HTML;
  $("lib").prepend(d);
  $("ed-close").onclick = () => edClose();
  $("ed-film").onchange = () => edChange(() => (ed.s.stock = $("ed-film").value));
  $("ed-paper").onchange = () => edChange(() => (ed.s.look = $("ed-paper").value));
  $("ed-tl").onclick = () => edTurn(-90);
  $("ed-tr").onclick = () => edTurn(90);
  $("ed-cmp").onclick = () => {
    if (!ed) return;
    ed.cmp = !ed.cmp;
    edCtrls();
    edRedraw();
  };
  $("ed-dust").onchange = () => edDust($("ed-dust").checked);
  $("ed-nr").onchange = () => edNr($("ed-nr").checked);
  $("ed-prev").onclick = () => edStep(-1);
  $("ed-next").onclick = () => edStep(1);
  $("ed-render").onclick = () => edRender();
  addEventListener("keydown", edKey);
  let bed = "";
  new ResizeObserver(() => {
    const b = $("ed-bed"),
      now = b.clientWidth + "x" + b.clientHeight;
    edFit();
    if (now !== bed) {
      bed = now;
      edRedraw();
    }
  }).observe($("ed-bed"));
}
// the work area's top on the page (--top: its height is the rest of the
// screen)
function edFit() {
  const w = $("ed-work");
  if (w && !$("ed").hidden)
    w.style.setProperty("--top", Math.round(w.getBoundingClientRect().top + scrollY) + "px");
}
function edSay(m, bad) {
  const el = $("ed-say");
  if (!el) return;
  el.textContent = m;
  el.classList.toggle("err", !!bad);
}
// the frame's JPEG against its recipe now: its state's words
function edState() {
  const s = ed.s,
    f = ed.f,
    o = f.out;
  if (!o) return "not rendered";
  return o.stock !== s.stock || o.look !== s.look || !vwSame(o.cmyd, f.cmyd) ||
    o.rotate !== f.rotate || o.dust !== f.dust || o.detail.nr_sensor !== f.detail.nr_sensor ||
    o.detail.nr_chroma !== f.detail.nr_chroma
    ? "out of date"
    : "rendered";
}
// the panel as the frame is now
function edCtrls() {
  if (!ed) return;
  const s = ed.s,
    f = ed.f,
    on = ed.ready && !vw.busy;
  $("ed-title").textContent = ed.id + " · frame " + NN(ed.n) + (f && f.name ? " " + f.name : "");
  $("ed-no").textContent = ed.n;
  $("ed-tab").textContent = NN(ed.n);
  if (!f) return;
  const state = edState();
  $("ed-st").textContent = state;
  $("ed-st").dataset.state = state;
  // the film among those of the scan's own film type, the paper among
  // those that print it ("" the stock's own print)
  const em = ems.find((e) => e.id === s.stock) || {},
    opt = (v, t, sel) => Object.assign(new Option(t, v), { selected: sel });
  $("ed-film").replaceChildren(...ems.filter((e) => e.mode === em.mode)
    .map((e) => opt(e.id, e.name, e.id === s.stock)));
  const fit = em.papers && ed.papers ? ed.papers.filter((p) => p.modes.includes(em.mode)) : [];
  $("ed-paper").replaceChildren(opt("", em.papers ? "The stock's own print" : "No papers for this film", !s.look),
    ...fit.map((p) => opt(p.id, p.name, p.id === s.look)));
  $("ed-film").disabled = !on;
  $("ed-paper").disabled = !on || !fit.length;
  $("ed-keys").innerHTML = "";
  "CMYD".split("").forEach((c, i) => {
    const r = document.createElement("div"),
      k = f.cmyd[i];
    r.className = "k";
    r.innerHTML = "<i>" + c + "</i><b>" + (k > 0 ? "+" : "") + k + "</b><span><kbd>" +
      keyFor(c.toLowerCase() + "+") + "</kbd><kbd>" + keyFor(c.toLowerCase() + "-") +
      '</kbd></span><button aria-label="' + c + ' minus">−</button><button aria-label="' + c +
      ' plus">+</button>';
    const b = r.querySelectorAll("button");
    b[0].onclick = () => edClick(i, -1);
    b[1].onclick = () => edClick(i, 1);
    b[0].disabled = b[1].disabled = !on;
    $("ed-keys").append(r);
  });
  for (const [id, a] of [["ed-tl", "left"], ["ed-tr", "right"], ["ed-prev", "prev"], ["ed-next", "next"],
                         ["ed-close", "esc"]])
    $(id).querySelector("kbd").textContent = a === "esc" ? "Esc" : keyFor(a);
  $("ed-tl").disabled = $("ed-tr").disabled = !on;
  $("ed-dust").checked = f.dust;
  $("ed-dust").disabled = !on || ed.dust === "busy";
  $("ed-nr").checked = f.detail.nr_sensor > 0;
  $("ed-nr").disabled = !on;
  const both = f.dust && ed.dust === "ok";
  $("ed-cmp").disabled = !both;
  $("ed-cmp").setAttribute("aria-pressed", String(both && ed.cmp));
  $("ed-note").textContent = "film and paper: the whole scan · noise reduction: in the JPEG (1:1)";
  edButtons();
}
// Render held while any render runs (viewer.js: one at a time)
function edButtons() {
  if (!ed || !$("ed-render")) return;
  $("ed-render").disabled = !ed.ready || !!vw.busy;
  $("ed-render").textContent = vw.busy === ed.id + "/" + ed.n ? "Rendering…" : "Render";
}

// frame n of scan id opened in the editor (viewer.js's Edit)
async function edOpen(id, n) {
  edBuild();
  await edFlush();
  const g = ++edGen;
  await ft("lookEnd").catch(() => {});
  ed = { id, n, g, s: null, f: null, raw: null, b: null, ready: false, dust: "", cmp: false,
         papers: ed && ed.papers };
  $("ed").hidden = false;
  $("lib").classList.add("editing");
  document.body.classList.add("rvon");
  edFit();
  for (const c of ["ed-a", "ed-b"]) $(c).width = $(c).height = 0;
  edCtrls();
  edSay("reading scans/" + id + "/scan.json");
  try {
    if (!libWritable()) throw new Error("no library open for writing (card C)");
    // the review holding this scan: its pending save first; a scan still
    // scanning is edited there
    if (typeof scanAt === "string" && scanAt === id) {
      await scanFlush();
      const q = await api("/api/tasks").catch(() => ({ tasks: [] }));
      if (q.tasks.some((x) => x.strip === id && /running|waiting|queued/.test(x.state)))
        throw new Error("this scan is still scanning: edit it in its review");
    }
    ed.papers = ed.papers || (await ft("papers"));
    const r = await scanRead(id);
    if (r.state !== "ok") throw new Error("scan.json " + r.state + ": " + r.why);
    const s = r.scan,
      f = s.frames.find((x) => x.n === n);
    if (!f || !f.raw) throw new Error("frame " + n + " has no raw in scan.json");
    if (!s.proxy) throw new Error("scan.json names no strip proxy (the strip's balance)");
    if (g !== edGen) return;
    ed.s = s;
    ed.f = f;
    edCtrls();
    const dir = await vwScanDir(id),
      file = async (path) => {
        try {
          return await (await vwHandle(dir, path)).getFile();
        } catch (e) {
          throw new Error(path + (e.name === "NotFoundError" ? " is not in the scan's folder" : ": " + libErr(e)));
        }
      },
      raw = await file(f.raw.file);
    if (raw.size !== f.raw.bytes)
      throw new Error(f.raw.file + " is " + raw.size + " bytes, scan.json recorded " + f.raw.bytes +
                      ": it changed since the scan");
    const proxy = new Uint8Array(await (await file(s.proxy)).arrayBuffer()),
      head = new Uint8Array(await raw.slice(0, VW_HEAD_BYTES).arrayBuffer());
    const b = await ft.t("lookBegin", [proxy.buffer, head.buffer], edRecipe(), proxy, head, raw.size);
    if (g !== edGen) return;
    ed.raw = raw;
    ed.b = b;
    // as scanned, and with the dust off when the frame has dust removal,
    // in one read; the dust failing, as scanned alone (read again)
    let done;
    if (f.dust) ed.dust = "busy";
    try {
      done = await edRead(g, true, f.dust);
      if (f.dust) ed.dust = "ok";
    } catch (e) {
      if (!f.dust || g !== edGen) throw e;
      ed.dust = e.message;
      await ft("lookRows", 0, null);
      done = await edRead(g, true, false);
    }
    if (g !== edGen || !done) return;
    ed.ready = true;
    edSay(ed.dust === "ok" ? "dust removed" + (dustGpu ? " on " + dustGpu : "")
      : f.dust ? "dust removal: " + ed.dust : "", f.dust && ed.dust !== "ok");
  } catch (e) {
    if (g !== edGen) return;
    if (ed.dust === "busy") ed.dust = e.message;
    // the dust failed, the frame as scanned is in: it prints without
    edSay("frame " + n + ": " + ((e && e.message) || e), true);
  }
  edCtrls();
  edRedraw();
}
// the recipe on the look's print
function edRecipe() {
  return { frame: ed.n, stock: ed.s.stock, look: ed.s.look, cmyd: ed.f.cmyd.slice(),
           rotate: ed.f.rotate, job: ed.s.job || ed.s.detected, edge: ED_EDGE };
}
// the DNG read through once, a band at a time, into the look as scanned
// (scanned) and through dust.js into the cleaned copy (cleaned: begun
// again first). -> false when another open came meanwhile
async function edRead(g, scanned, cleaned) {
  const b = ed.b,
    raw = ed.raw,
    f = ed.f;
  let clean = null;
  if (cleaned) {
    if (b.rowBytes !== b.columns * 6)
      throw new Error(f.raw.file + ": rows of " + b.rowBytes + " bytes; dust removal reads 16-bit RGB");
    edSay("dust removal: starting the GPU");
    clean = await dustCleaner(b.columns, b.rows, f.ppi || ed.s.ppi);
    await ft("lookRows", 1, null);
  }
  try {
    for (let row = 0; row < b.rows; row += ED_BAND_ROWS) {
      if (g !== edGen) return false;
      const at = b.data + row * b.rowBytes,
        want = Math.min(ED_BAND_ROWS, b.rows - row) * b.rowBytes,
        band = new Uint8Array(await raw.slice(at, at + want).arrayBuffer());
      if (band.length !== want) throw new Error(f.raw.file + " ended before its last row");
      // the cleaner copies the band: it goes on to the engine after
      const rows = clean ? await clean.push(band) : null;
      if (scanned) await ft.t("lookRows", [band.buffer], 0, band);
      if (rows && rows.length) await ft.t("lookRows", [rows.buffer], 1, rows);
      edSay((clean ? (dustGpu ? "dust removal on " + dustGpu + ", " : "dust removal, ") : "") + "reading " +
            f.raw.file + " " + Math.floor((100 * (row + want / b.rowBytes)) / b.rows) + " %");
    }
    if (clean) clean.end();
  } finally {
    if (clean) clean.free();
  }
  return true;
}

// the print drawn again for the latest state (requests coalesce: one
// print at a time, the ones asked in between are never drawn)
const edDraw = { want: 0, busy: 0 };
function edRedraw() {
  edDraw.want++;
  if (edDraw.busy) return;
  edDraw.busy = 1;
  (async () => {
    try {
      for (let done = -1; done !== edDraw.want; ) {
        done = edDraw.want;
        await edDrawNow();
      }
    } catch (e) {
      edSay(e.message, true);
    } finally {
      edDraw.busy = 0;
    }
  })();
}
// the canvas transform that shows rows of w x h as EXIF orientation o
// says (2 to 8: mirrored and turned; 5 to 8 swap the sides)
function edOrient(x, o, w, h) {
  x.setTransform(...({ 2: [-1, 0, 0, 1, w, 0], 3: [-1, 0, 0, -1, w, h], 4: [1, 0, 0, -1, 0, h],
                       5: [0, 1, 1, 0, 0, 0], 6: [0, 1, -1, 0, h, 0], 7: [0, -1, -1, 0, h, w],
                       8: [0, -1, 1, 0, 0, w] }[o] || [1, 0, 0, 1, 0, 0]));
}
// the print in its bed: with the dust off when the frame has dust
// removal and its copy is in; Before / after: as scanned beside it. The
// engine prints the rows as the DNG stores them (scan order: a frame
// lies transposed, its turn 0 is EXIF 5); the canvas shows them turned
async function edDrawNow() {
  if (!ed || !ed.ready || $("ed").hidden) return;
  const g = ed.g,
    bed = $("ed-bed"),
    dpr = devicePixelRatio,
    clean = ed.f.dust && ed.dust === "ok",
    cmp = clean && ed.cmp,
    swap = ed.f.rotate % 180 === 0,
    lw = swap ? ed.b.height : ed.b.width,
    lh = swap ? ed.b.width : ed.b.height,
    capH = cmp ? 20 : 0,
    W = ((cmp ? (bed.clientWidth - 8) / 2 : bed.clientWidth) - 8) * dpr,
    H = (bed.clientHeight - 8 - capH) * dpr,
    k = Math.min(W / lw, H / lh);
  if (!(k > 0)) return;
  const edge = Math.max(16, Math.round(Math.max(lw, lh) * Math.min(k, 1)));
  const a = await ft("lookPrint", clean ? 1 : 0, edge),
    b = cmp ? await ft("lookPrint", 0, edge) : null;
  if (!ed || ed.g !== g) return;
  for (const [id, d] of [["ed-a", a], ["ed-b", b]]) {
    if (!d) continue;
    const c = $(id),
      side = d.orientation >= 5,
      tw = side ? d.h : d.w,
      th = side ? d.w : d.h,
      bm = await createImageBitmap(new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h)),
      s = Math.min(W / tw, H / th) / dpr;
    c.width = tw;
    c.height = th;
    c.style.width = tw * s + "px";
    c.style.height = th * s + "px";
    const x = c.getContext("2d");
    edOrient(x, d.orientation, d.w, d.h);
    x.drawImage(bm, 0, 0);
    x.setTransform(1, 0, 0, 1, 0, 0);
    bm.close();
  }
  $("ed-fb").hidden = !cmp;
  $("ed-ca").textContent = cmp ? "dust removed" : "";
}

// a change to the recipe (f: makes it on ed.s and ed.f): the look's print
// told, scan.json kept, drawn again; one the engine refuses (a click the
// film cannot take) is undone and said
async function edChange(f) {
  if (!ed || !ed.ready) return;
  const was = JSON.stringify([ed.s.stock, ed.s.look, ed.f.cmyd, ed.f.rotate]);
  f();
  try {
    await ft("lookSet", edRecipe());
  } catch (e) {
    [ed.s.stock, ed.s.look, ed.f.cmyd, ed.f.rotate] = JSON.parse(was);
    await ft("lookSet", edRecipe()).catch(() => {});
    edCtrls();
    return edSay(e.message, true);
  }
  edSay("");
  edCtrls();
  edSave();
  edRedraw();
}
const edClick = (i, d) => edChange(() => (ed.f.cmyd[i] += d));
const edTurn = (d) => edChange(() => (ed.f.rotate = (ed.f.rotate + d + 360) % 360));
// dust removal on or off: kept; on, the cleaned copy made when there is
// none (the DNG read again through dust.js)
async function edDust(on) {
  if (!ed || !ed.ready) return;
  ed.f.dust = on;
  edSave();
  if (on && ed.dust !== "ok") {
    const g = ed.g;
    ed.dust = "busy";
    edCtrls();
    try {
      if (!(await edRead(g, false, true))) return;
      ed.dust = "ok";
      edSay("dust removed" + (dustGpu ? " on " + dustGpu : ""));
    } catch (e) {
      if (g !== edGen) return;
      ed.dust = e.message;
      edSay("dust removal: " + e.message, true);
    }
  }
  edCtrls();
  edRedraw();
}
// noise reduction on or off: kept (the JPEG's; libft ft_share_detail on)
function edNr(on) {
  if (!ed || !ed.ready) return;
  ed.f.detail = Object.assign({}, on ? NR_ON : NR_OFF);
  edSave();
  edCtrls();
  edSay("noise reduction " + (on ? "on" : "off") + ": seen in the JPEG once rendered, at 1:1");
}

// the frame's choices into scan.json (read again and written whole, after
// the writes queued on it), one write at a time: a change made while one
// is on its way goes in the next, started once the last is through (a
// burst: at most two writes, at the library's pace) -> a promise of true
// once written (false: refused, said)
let edDue = null,
  edWriting = null;
function edSave() {
  const want = { id: ed.id, n: ed.n, stock: ed.s.stock, look: ed.s.look, cmyd: ed.f.cmyd.slice(),
                 rotate: ed.f.rotate, dust: ed.f.dust, detail: Object.assign({}, ed.f.detail) };
  // another frame's waiting choices on their way first: never merged
  if (edDue && (edDue.want.id !== want.id || edDue.want.n !== want.n)) edFlush();
  if (!edDue) {
    let y;
    const d = (edDue = { p: new Promise((r) => (y = r)), y, want });
    (edWriting || Promise.resolve()).then(() => edDue === d && edFlush());
  }
  edDue.want = want;
  return edDue.p;
}
// the waiting write on its way now (a frame switch, the editor closing)
function edFlush() {
  const d = edDue;
  if (!d) return Promise.resolve(true);
  edDue = null;
  edWriting = d.p;
  d.p.then(() => edWriting === d.p && (edWriting = null));
  edWrite(d.want).then(() => d.y(true), (e) => {
    edSay("not kept: " + e.message, true);
    d.y(false);
  });
  return d.p;
}
async function edWrite(w) {
  await (scanChains.get(w.id) || Promise.resolve()).catch(() => {});
  const now = await scanRead(w.id);
  if (now.state !== "ok") throw new Error("scan.json " + now.state + ": " + now.why);
  const f = now.scan.frames.find((x) => x.n === w.n);
  if (!f) throw new Error("frame " + w.n + " is no longer in scan.json");
  now.scan.stock = w.stock;
  now.scan.look = w.look;
  Object.assign(f, { cmyd: w.cmyd, rotate: w.rotate, dust: w.dust,
                     detail: Object.assign({}, f.detail, w.detail) });
  await scanWrite(w.id, now.scan);
}

// Render: the choices kept first, then the frame's JPEG made again
// (viewer.js: one render at a time), its new recipe read back
async function edRender() {
  if (!ed || !ed.ready) return;
  const { id, n, g } = ed;
  if (!(await edFlush())) return;
  await vwRender(id, n, (m, bad) => {
    if (ed && ed.g === g) edSay(m, bad);
  });
  const r = await scanRead(id).catch(() => null);
  if (!ed || ed.g !== g || !r || r.state !== "ok") return;
  const f = r.scan.frames.find((x) => x.n === n);
  if (f) ed.f.out = f.out;
  edCtrls();
}
// the scan's next (d 1) or previous (-1) frame with a raw
function edStep(d) {
  if (!ed || !ed.s) return;
  const ns = ed.s.frames.filter((x) => x.raw).map((x) => x.n),
    i = ns.indexOf(ed.n) + d;
  if (i >= 0 && i < ns.length) edOpen(ed.id, ns[i]);
}
// the editor closed: its choices kept, the look let go, the library again
async function edClose() {
  if (!ed && (!$("ed") || $("ed").hidden)) return;
  edGen++;
  ed = null;
  await edFlush();
  await ft("lookEnd").catch(() => {});
  $("ed").hidden = true;
  $("lib").classList.remove("editing");
  document.body.classList.remove("rvon");
  if (location.hash === "#lib") vwShow();
}
// the review's preset's keys (review.js KEYMAPS): the clicks, the turn,
// the frames, Esc closes; none in a field
function edKey(e) {
  if (!ed || location.hash !== "#lib" || $("ed").hidden || e.ctrlKey || e.metaKey || e.altKey) return;
  if (/INPUT|SELECT|TEXTAREA/.test(e.target.tagName)) return;
  const k = e.key.length === 1 ? e.key : e.key.toLowerCase(),
    a = Object.assign({}, COMMON, KEYMAPS[preset()])[k] || Object.assign({}, COMMON, KEYMAPS[preset()])[k.toLowerCase()];
  if (!a) return;
  const m = a.match(/^([cmyd])([+-])$/),
    go = m ? () => edClick("cmyd".indexOf(m[1]), m[2] === "+" ? 1 : -1)
      : { left: () => edTurn(-90), right: () => edTurn(90), prev: () => edStep(-1),
          next: () => edStep(1), esc: () => edClose(),
          reset: () => edChange(() => (ed.f.cmyd = [0, 0, 0, 0])) }[a];
  if (!go) return;
  e.preventDefault();
  go();
}
