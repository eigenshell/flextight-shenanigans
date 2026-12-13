// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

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
<div id="ed-bed"><figure id="ed-fb" hidden><canvas id="ed-b" width="0" height="0"></canvas><figcaption>base</figcaption></figure><figure><canvas id="ed-a" width="0" height="0"></canvas><figcaption id="ed-ca"></figcaption></figure></div>
<aside><h2><em id="ed-tab">—</em>Edit</h2><div class="pan">
<div class="ed-n"><b id="ed-no">—</b><span id="ed-st" class="vw-st"></span></div>
<div class="row"><select id="ed-film" aria-label="Film" title="the film stock the whole scan prints as"></select><select id="ed-paper" aria-label="Paper" title="the paper the whole scan prints on"></select></div>
<div id="ed-keys"></div>
<div class="row"><button id="ed-tl" title="turn left">↺<kbd></kbd></button><button id="ed-tr" title="turn right">↻<kbd></kbd></button><button id="ed-cmp" aria-pressed="false" title="the base beside it: no C/M/Y/D clicks, no dust removal">Base / current</button><button id="ed-reset" title="back to base: C/M/Y/D to 0, dust removal off, noise reduction as a new scan has it">Reset<kbd></kbd></button></div>
<div class="row"><button class="tog" id="ed-dust" aria-pressed="false">Dust removal</button><button class="tog" id="ed-nr" aria-pressed="false">Noise reduction</button></div>
<div class="row acts"><button id="ed-prev" aria-label="previous frame">‹<kbd></kbd></button><button id="ed-render">Develop</button><button id="ed-next" aria-label="next frame">›<kbd></kbd></button></div>
<p class="note" id="ed-note"></p></div></aside></div>`;

let ed = null,
  edLatestOpen = 0;

function edBuild() {
  if ($("ed")) return;
  const styleElement = document.createElement("style");
  styleElement.textContent = ED_CSS;
  document.head.append(styleElement);
  const d = document.createElement("div");
  d.id = "ed";
  d.hidden = true;
  d.innerHTML = ED_HTML;
  $("lib").prepend(d);
  $("ed-close").onclick = () => edClose();
  $("ed-film").onchange = () => edChange(() => (ed.scan.emulsion = $("ed-film").value));
  $("ed-paper").onchange = () => edChange(() => (ed.scan.paper = $("ed-paper").value));
  $("ed-tl").onclick = () => edTurn(-90);
  $("ed-tr").onclick = () => edTurn(90);
  $("ed-cmp").onclick = async () => {
    if (!ed) return;
    ed.compare = !ed.compare;
    await edCtrls();
    edRedraw();
  };
  $("ed-reset").onclick = () => edReset();
  toggleWire($("ed-dust"), edDust);
  toggleWire($("ed-nr"), edNr);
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
function edFit() {
  const w = $("ed-work");
  if (w && !$("ed").hidden)
    w.style.setProperty("--top", Math.round(w.getBoundingClientRect().top + scrollY) + "px");
}
const ED_DUST_FAILED = "it could not run on this frame";
function edSay(m, bad) {
  const el = $("ed-say");
  if (!el) return;
  el.textContent = m;
  el.classList.toggle("err", !!bad);
}
let edCtrlsLatestCall = 0;
async function edCtrls() {
  if (!ed) return;
  const e = ed,
    thisCall = ++edCtrlsLatestCall;
  $("ed-title").textContent = ed.id + " · frame " + NN(ed.n) + (ed.frame && ed.frame.name ? " " + ed.frame.name : "") +
    (ed.frame && ed.scan ? " · " + (ed.frame.ppi || ed.scan.ppi) + " ppi" : "") +
    (ed.layout ? " · " + ed.layout.columns + " × " + ed.layout.rows + " px" : "");
  $("ed-no").textContent = ed.n;
  $("ed-tab").textContent = NN(ed.n);
  if (!ed.frame) return;
  const v = await ft("editorView", { emulsion: ed.scan.emulsion, paper: ed.scan.paper, frame: ed.frame });
  if (ed !== e || thisCall !== edCtrlsLatestCall) return;
  const f = ed.frame,
    on = ed.ready && !vw.renderingFrameKey;
  $("ed-st").textContent = v.state;
  $("ed-st").dataset.state = v.state;
  const option = (id, t, sel) => Object.assign(new Option(t, id), { selected: sel });
  $("ed-film").replaceChildren(...v.films.map((x) => option(x.id, x.name, x.selected)));
  $("ed-paper").replaceChildren(option("", v.own, v.own_selected),
    ...v.papers.map((x) => option(x.id, x.name, x.selected)));
  $("ed-film").disabled = !on;
  $("ed-paper").disabled = !on || !v.papers.length;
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
                         ["ed-reset", "reset"], ["ed-close", "esc"]])
    $(id).querySelector("kbd").textContent = a === "esc" ? "Esc" : keyFor(a);
  $("ed-tl").disabled = $("ed-tr").disabled = $("ed-reset").disabled = !on;
  toggleSet($("ed-dust"), f.dust);
  $("ed-dust").disabled = !on || ed.dustState === "busy";
  toggleSet($("ed-nr"), f.detail.nr_sensor > 0);
  $("ed-nr").disabled = !on;
  $("ed-cmp").disabled = !ed.ready;
  $("ed-cmp").setAttribute("aria-pressed", String(ed.ready && ed.compare));
  $("ed-note").textContent = "film and paper: the whole scan · noise reduction: in the JPEG (1:1)";
  edButtons();
}
function edButtons() {
  if (!ed || !$("ed-render")) return;
  $("ed-render").disabled = !ed.ready || !!vw.renderingFrameKey;
  $("ed-render").textContent = vw.renderingFrameKey === ed.id + "/" + ed.n ? "Developing…" : "Develop";
}

async function edOpen(id, n) {
  edBuild();
  await edFlush();
  const openGeneration = ++edLatestOpen,
    openStartedAt = performance.now();
  await ft("lookEnd").catch(() => {});
  ed = { id, n, openGeneration, scan: null, frame: null, rawFile: null, layout: null, ready: false, dustState: "", compare: false };
  $("ed").hidden = false;
  $("lib").classList.add("editing");
  document.body.classList.add("rvon");
  edFit();
  for (const c of ["ed-a", "ed-b"]) $(c).width = $(c).height = 0;
  await edCtrls();
  logSay("editor", "open scans/" + id + "/scan.json frame " + n);
  edSay("opening…");
  try {
    if (!libWritable()) throw new Error("no library open for writing (the Library card)");
    const reviewHoldsThisScan = typeof openScanId === "string" && openScanId === id;
    if (reviewHoldsThisScan) {
      await scanFlush();
      const q = await api("/api/tasks").catch(() => ({ tasks: [] }));
      if (q.tasks.some((x) => x.strip === id && /running|waiting|queued/.test(x.state)))
        throw new Error("this scan is still scanning: edit it in its review");
    }
    const r = await scanRead(id),
      v = await vwCheck(r, n, null),
      s = r.scan,
      f = s.frames.find((x) => x.n === n);
    if (openGeneration !== edLatestOpen) return;
    ed.scan = s;
    ed.frame = f;
    await edCtrls();
    const dir = await vwScanDir(id),
      file = async (path) => {
        try {
          return await libScanFile(id, dir, path);
        } catch (e) {
          throw new Error(path + (e.name === "NotFoundError" ? " is not in the scan's folder" : ": " + libErr(e)), { cause: e });
        }
      },
      raw = await file(v.raw);
    await vwCheck(r, n, raw.size);
    const proxy = new Uint8Array(await (await file(v.proxy)).arrayBuffer()),
      head = new Uint8Array(await raw.slice(0, await ft("dngHeadBytes")).arrayBuffer());
    const b = await ft.t("lookBegin", [proxy.buffer, head.buffer], await edRecipe(), proxy, head, raw.size);
    if (openGeneration !== edLatestOpen) return;
    ed.rawFile = raw;
    ed.layout = b;
    if (!(await edReadScanned(openGeneration)) || openGeneration !== edLatestOpen) return;
    if (f.dust) {
      ed.dustState = "busy";
      try {
        if (!(await edClean(openGeneration))) return;
        ed.dustState = "ok";
      } catch (e) {
        if (openGeneration !== edLatestOpen) return;
        ed.dustState = textForUser(e, ED_DUST_FAILED);
      }
    }
    ed.ready = true;
    logSay("editor", "frame " + n + " opened in " + Math.round(performance.now() - openStartedAt) + " ms" +
      (b.lookPpi ? " at " + b.lookPpi + " ppi" : "") + (f.dust ? ", dust " + ed.dustState : ""));
    const dustFailed = f.dust && ed.dustState !== "ok";
    edSay(dustFailed ? "dust removal: " + ed.dustState : "", dustFailed);
  } catch (e) {
    if (openGeneration !== edLatestOpen) return;
    if (ed.dustState === "busy") ed.dustState = textForUser(e, ED_DUST_FAILED);
    logSay("editor", "frame " + n + ": open failed: " + ((e && e.message) || e));
    edSay("frame " + n + ": " + textForUser(e, "it could not be opened: open it again"), true);
  }
  await edCtrls();
  edRedraw();
}
async function edRecipe() {
  return { frame: ed.n, emulsion: ed.scan.emulsion, paper: ed.scan.paper, cmyd: ed.frame.cmyd.slice(),
           rotate: ed.frame.rotate, job: ed.scan.job || ed.scan.detected, edge: (await libSizes()).look_long_side_px };
}
async function edReadRowsOneIn(rowStep, firstKeptRow, keptRowCount) {
  const layout = ed.layout,
    at = (keptRow) => layout.data + keptRow * rowStep * layout.rowBytes;
  if (rowStep === 1)
    return new Uint8Array(await ed.rawFile.slice(at(firstKeptRow), at(firstKeptRow) + keptRowCount * layout.rowBytes).arrayBuffer());
  const rows = [];
  for (let k = firstKeptRow; k < firstKeptRow + keptRowCount; k++)
    rows.push(ed.rawFile.slice(at(k), at(k) + layout.rowBytes).arrayBuffer());
  const band = new Uint8Array(keptRowCount * layout.rowBytes);
  (await Promise.all(rows)).forEach((r, k) => band.set(new Uint8Array(r), k * layout.rowBytes));
  return band;
}
async function edReadScanned(openGeneration) {
  const layout = ed.layout,
    frame = ed.frame,
    keptRows = Math.ceil(layout.rows / layout.rowStep),
    rowsPerBand = (await libSizes()).look_band_rows;
  for (let kept = 0; kept < keptRows; kept += rowsPerBand) {
    if (openGeneration !== edLatestOpen) return false;
    const count = Math.min(rowsPerBand, keptRows - kept),
      band = await edReadRowsOneIn(layout.rowStep, kept, count);
    if (band.length !== count * layout.rowBytes) {
      logSay("editor", frame.raw.file + ": short read at kept row " + kept + ": " + band.length + " of " + count * layout.rowBytes + " bytes");
      throw new Error("its raw file is incomplete");
    }
    await ft.t("lookRows", [band.buffer], 0, band);
    edSay("opening " + Math.floor((100 * (kept + count)) / keptRows) + " %");
  }
  return true;
}
async function edClean(openGeneration) {
  const look = await ft("lookScannedRows"),
    rowBytes = look.columns * 6,
    rowsPerBand = (await libSizes()).look_band_rows;
  const cleaner = await dustCleaner(look.columns, look.count, ed.layout.lookPpi);
  await ft("lookRows", 1, null);
  try {
    for (let row = 0; row < look.count; row += rowsPerBand) {
      if (openGeneration !== edLatestOpen) return false;
      const band = look.rows.slice(row * rowBytes, Math.min(look.count, row + rowsPerBand) * rowBytes),
        cleaned = await cleaner.pushCopyOf(band);
      if (cleaned.length) await ft.t("lookRows", [cleaned.buffer], 1, cleaned);
    }
    await cleaner.end();
  } finally {
    cleaner.free();
  }
  return true;
}

const edDraw = { requested: 0, drawing: 0 };
function edRedraw() {
  edDraw.requested++;
  if (edDraw.drawing) return;
  edDraw.drawing = 1;
  (async () => {
    try {
      for (let done = -1; done !== edDraw.requested; ) {
        done = edDraw.requested;
        await edDrawNow();
      }
    } catch (e) {
      edSay(textForUser(e, "the frame could not be drawn: open it again"), true);
    } finally {
      edDraw.drawing = 0;
    }
  })();
}
async function edDrawNow() {
  if (!ed || !ed.ready || $("ed").hidden) return;
  const openGeneration = ed.openGeneration,
    bed = $("ed-bed"),
    dpr = devicePixelRatio,
    clean = ed.frame.dust && ed.dustState === "ok",
    cmp = ed.compare,
    fit = await ft("editorFit", { bed_width: bed.clientWidth, bed_height: bed.clientHeight, dpr, compare: cmp,
                                  rotate: ed.frame.rotate, width: ed.layout.width, height: ed.layout.height });
  if (!fit.edge || !ed || ed.openGeneration !== openGeneration) return;
  const a = await ft("lookPrint", clean ? 1 : 0, fit.edge),
    b = cmp ? await ft("lookPrintBase", fit.edge) : null;
  if (!ed || ed.openGeneration !== openGeneration) return;
  const prints = [a, b].filter((d) => d),
    sizes = await ft("editorCanvas", { width: fit.width, height: fit.height, dpr,
                                       prints: prints.map((d) => ({ w: d.w, h: d.h, orientation: d.orientation })) }),
    turns = await Promise.all(prints.map((d) => libRule("turn", { orientation: d.orientation, width: d.w, height: d.h })));
  if (!ed || ed.openGeneration !== openGeneration) return;
  for (const [id, d] of [["ed-a", a], ["ed-b", b]]) {
    if (!d) continue;
    const canvas = $(id),
      canvasSize = sizes[prints.indexOf(d)],
      turn = turns[prints.indexOf(d)].transform,
      bitmap = await createImageBitmap(new ImageData(new Uint8ClampedArray(d.rgba.buffer), d.w, d.h));
    canvas.width = canvasSize.width;
    canvas.height = canvasSize.height;
    canvas.style.width = canvasSize.css_width + "px";
    canvas.style.height = canvasSize.css_height + "px";
    const context = canvas.getContext("2d");
    context.setTransform(...turn);
    context.drawImage(bitmap, 0, 0);
    context.setTransform(1, 0, 0, 1, 0, 0);
    bitmap.close();
  }
  $("ed-fb").hidden = !cmp;
  $("ed-ca").textContent = cmp ? "current" : "";
}

async function edChange(applyChange) {
  if (!ed || !ed.ready) return;
  const recipeBefore = JSON.stringify([ed.scan.emulsion, ed.scan.paper, ed.frame.cmyd, ed.frame.rotate]);
  applyChange();
  try {
    await ft("lookSet", await edRecipe());
  } catch (e) {
    [ed.scan.emulsion, ed.scan.paper, ed.frame.cmyd, ed.frame.rotate] = JSON.parse(recipeBefore);
    await ft("lookSet", await edRecipe()).catch(() => {});
    await edCtrls();
    return edSay(textForUser(e, "this change could not be made: nothing changed"), true);
  }
  edSay("");
  const drawn = edCtrls();
  edSave();
  edRedraw();
  await drawn;
}
async function edReset() {
  if (!ed || !ed.ready) return;
  const opened = ed,
    reset = await ft("printRules", "reset", "{}");
  if (ed !== opened) return;
  ed.frame.detail = reset.detail;
  await edChange(() => (ed.frame.cmyd = reset.cmyd));
  if (ed && !!ed.frame.dust !== reset.dust) await edDust(reset.dust);
}
const edClick = (cmydIndex, clicks) => edChange(() => (ed.frame.cmyd[cmydIndex] += clicks));
const edTurn = (degrees) => edChange(() => (ed.frame.rotate = (ed.frame.rotate + degrees + 360) % 360));
async function edDust(on) {
  if (!ed || !ed.ready) return;
  ed.frame.dust = on;
  edSave();
  if (on && ed.dustState !== "ok") {
    const openGeneration = ed.openGeneration;
    ed.dustState = "busy";
    const drawn = edCtrls();
    try {
      if (!(await edClean(openGeneration))) return;
      ed.dustState = "ok";
      edSay("");
    } catch (e) {
      if (openGeneration !== edLatestOpen) return;
      ed.dustState = textForUser(e, ED_DUST_FAILED);
      edSay("dust removal: " + ed.dustState, true);
    }
    await drawn;
  }
  await edCtrls();
  edRedraw();
}
async function edNr(on) {
  if (!ed || !ed.ready) return;
  const opened = ed,
    detail = await ft("printRules", "detail", JSON.stringify({ on }));
  if (ed !== opened) return;
  ed.frame.detail = detail;
  edSave();
  const drawn = edCtrls();
  edSay("noise reduction " + (on ? "on" : "off") + ": seen in the JPEG once developed, at 1:1");
  await drawn;
}

let edPendingWrite = null,
  edWriteInFlight = null;
function edSave() {
  const want = { id: ed.id, n: ed.n, emulsion: ed.scan.emulsion, paper: ed.scan.paper, cmyd: ed.frame.cmyd.slice(),
                 rotate: ed.frame.rotate, dust: ed.frame.dust, detail: Object.assign({}, ed.frame.detail) };
  const pendingIsOtherFrame = edPendingWrite && (edPendingWrite.want.id !== want.id || edPendingWrite.want.n !== want.n);
  if (pendingIsOtherFrame) edFlush();
  if (!edPendingWrite) {
    let resolveWritten;
    const pending = (edPendingWrite = { p: new Promise((r) => (resolveWritten = r)), resolveWritten, want });
    (edWriteInFlight || Promise.resolve()).then(() => edPendingWrite === pending && edFlush());
  }
  edPendingWrite.want = want;
  return edPendingWrite.p;
}
function edFlush() {
  const pending = edPendingWrite;
  if (!pending) return Promise.resolve(true);
  edPendingWrite = null;
  edWriteInFlight = pending.p;
  pending.p.then(() => edWriteInFlight === pending.p && (edWriteInFlight = null));
  edWrite(pending.want).then(() => pending.resolveWritten(true), (e) => {
    edSay("not kept: " + textForUser(e, "this frame's settings could not be saved"), true);
    pending.resolveWritten(false);
  });
  return pending.p;
}
async function edWrite(wanted) {
  await (scanWriteQueues.get(wanted.id) || Promise.resolve()).catch(() => {});
  const merged = await ft("editorMerge", { read: await scanRead(wanted.id), want: wanted });
  if (merged.why) throw new Error(merged.why);
  await scanWrite(wanted.id, merged.scan);
}

async function edRender() {
  if (!ed || !ed.ready) return;
  const { id, n, openGeneration } = ed;
  if (!(await edFlush())) return;
  await vwRender(id, n, (m, bad) => {
    if (ed && ed.openGeneration === openGeneration) edSay(m, bad);
  });
  const r = await scanRead(id).catch(() => null);
  if (!ed || ed.openGeneration !== openGeneration || !r || r.state !== "ok") return;
  const f = r.scan.frames.find((x) => x.n === n);
  if (f) ed.frame.out = f.out;
  await edCtrls();
}
function edStep(direction) {
  if (!ed || !ed.scan) return;
  const framesWithRaw = ed.scan.frames.filter((x) => x.raw).map((x) => x.n),
    index = framesWithRaw.indexOf(ed.n) + direction;
  if (index >= 0 && index < framesWithRaw.length) edOpen(ed.id, framesWithRaw[index]);
}
async function edClose() {
  if (!ed && (!$("ed") || $("ed").hidden)) return;
  edLatestOpen++;
  ed = null;
  await edFlush();
  await ft("lookEnd").catch(() => {});
  $("ed").hidden = true;
  $("lib").classList.remove("editing");
  document.body.classList.remove("rvon");
  if (location.hash === "#lib") vwShow();
}
function edKey(e) {
  if (!ed || location.hash !== "#lib" || $("ed").hidden || e.ctrlKey || e.metaKey || e.altKey) return;
  if (/INPUT|SELECT|TEXTAREA/.test(e.target.tagName)) return;
  const keys = KM ? KM.keys[preset()] : {},
    k = e.key.length === 1 ? e.key : e.key.toLowerCase(),
    a = keys[k] || keys[k.toLowerCase()];
  if (!a) return;
  const m = a.match(/^([cmyd])([+-])$/),
    go = m ? () => edClick("cmyd".indexOf(m[1]), m[2] === "+" ? 1 : -1)
      : { left: () => edTurn(-90), right: () => edTurn(90), prev: () => edStep(-1),
          next: () => edStep(1), esc: () => edClose(),
          reset: () => edReset() }[a];
  if (!go) return;
  e.preventDefault();
  go();
}
