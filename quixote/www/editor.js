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
#ed-keys{margin-top:8px}#ed aside .row:has(#ed-film) select{flex:1 0 100%}#ed aside :is(button,select){min-height:36px}#ed aside label{min-height:30px;border:0;gap:6px}
#ed kbd{font:700 10px var(--m);background:var(--yel);color:var(--ink);border:2px solid var(--ink);padding:0 3px;margin-right:3px;white-space:nowrap;text-transform:none}
#ed .acts{display:grid;grid-template-columns:1fr 2fr 1fr}#ed-render{background:var(--yel)}
#lib.editing>:not(#ed){display:none}
@media (max-width:700px){#ed .ed-work{display:block;height:auto}#ed .ed-top{flex-wrap:wrap}#ed-bed{height:60vh;margin:10px 0 20px}#ed aside{max-height:none}#ed .pan{overflow:visible}}`;
const ED_HTML = `<div class="ed-work" id="ed-work">
<div class="row ed-top"><b id="ed-title"></b><span class="note" id="ed-say" role="status"></span><button id="ed-close">Close<kbd></kbd></button></div>
<div id="ed-bed"><figure id="ed-fb" hidden><canvas id="ed-b" width="0" height="0"></canvas><figcaption>base</figcaption></figure><figure><canvas id="ed-a" width="0" height="0"></canvas><figcaption id="ed-ca"></figcaption></figure></div>
<aside><h2><em id="ed-tab">—</em>Edit</h2><div class="pan">
<div class="ed-n"><b id="ed-no">—</b><span id="ed-st" class="vw-st"></span></div>
<div class="row"><select id="ed-film" aria-label="Film" title="the film stock the whole scan prints as"></select><select id="ed-paper" aria-label="Paper" title="the paper this frame prints on"></select></div>
<div id="ed-keys"></div>
<div class="row"><button id="ed-tl" title="turn left">↺<kbd></kbd></button><button id="ed-tr" title="turn right">↻<kbd></kbd></button><button id="ed-cmp" aria-pressed="false" title="the base beside it: no C/M/Y/D, no tone sliders, no dust removal">Base / current</button><button id="ed-reset" title="back to base: every slider to 0, dust removal off, noise reduction as a new scan has it">Reset<kbd></kbd></button></div>
<div class="row"><button class="tog" id="ed-dust" aria-pressed="false">Dust removal</button><button class="tog" id="ed-nr" aria-pressed="false">Noise reduction</button></div>
<div class="row acts"><button id="ed-prev" aria-label="previous frame">‹<kbd></kbd></button><button id="ed-render">Develop</button><button id="ed-next" aria-label="next frame">›<kbd></kbd></button></div>
<p class="note" id="ed-note"></p></div></aside></div>`;

let ed = null,
  edLatestOpen = 0,
  edOpenedAt = "",
  edIdWithLogStarted = "";

function edLog({ id }, topic, by, fields) {
  const { from, to, kept } = fields,
    isChanged = fields.changed ?? !isSameValue(from, kept ?? to);
  return printIsSetBy(scanLog(id, topic, { ...fields, by, screen: "editor", changed: isChanged ? undefined : false }), id);
}
const edNoiseReductionOf = (detail) => detail.nr_sensor > 0;
const ED_SETTING_BY_TOPIC = {
  "film.chosen": ({ scan }) => scan.emulsion,
  "paper.chosen": ({ frame }) => frame.paper,
  "frame.colour": ({ frame }) => frame.cmyd.slice(),
  "frame.tone": ({ frame }) => frame.tone.slice(),
  "frame.turned": ({ frame }) => frame.rotate,
  "frame.dust": ({ frame }) => !!frame.dust,
  "frame.noise_reduction": ({ frame }) => edNoiseReductionOf(frame.detail),
};
const edSettingOrUndefined = (opened, topic) => (opened.frame ? ED_SETTING_BY_TOPIC[topic](opened) : undefined);
function edKeepAll(opened) {
  for (const topic of Object.keys(ED_SETTING_BY_TOPIC)) opened.kept[topic] = edSettingOrUndefined(opened, topic);
}
function edLogSetting(opened, topic, by, fields) {
  return edLog(opened, topic, by, topic === "film.chosen" ? fields : { frame: opened.n, ...fields });
}
function edLogNotMade(opened, topic, by, to) {
  edLogSetting(opened, topic, by, { from: opened.kept[topic], to, changed: false });
}
const edActionBegun = (opened, topic, by) => ({
  done: (outcome) => edLogSetting(opened, topic, by, outcome),
  notDone: (outcome) => edLogSetting(opened, topic, by, { ...outcome, changed: false }),
});
const edFilm = (id) => ({ topic: "film.chosen", to: id, set: ({ scan }) => (scan.emulsion = id) }),
  edPaper = (id) => ({ topic: "paper.chosen", to: id, set: ({ frame }) => (frame.paper = id) }),
  edPaperPick = (id) => ({ ...edPaper(id), onAccepted: () => paperPicked(id) }),
  edColour = (cmyd, pressed) => ({ topic: "frame.colour", to: cmyd, pressed, set: ({ frame }) => (frame.cmyd = cmyd) }),
  edTone = (tone, pressed) => ({ topic: "frame.tone", to: tone, pressed, set: ({ frame }) => (frame.tone = tone) }),
  edRotation = (rotate, degrees) => ({ topic: "frame.turned", to: rotate, pressed: { degrees }, set: ({ frame }) => (frame.rotate = rotate) }),
  edNoiseReduction = (detail) => ({ topic: "frame.noise_reduction", to: edNoiseReductionOf(detail),
                                    set: ({ frame }) => (frame.detail = detail) });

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
  $("ed-film").onchange = () => edFilmPick($("ed-film").value);
  $("ed-paper").onchange = () => edChange([edPaperPick($("ed-paper").value)]);
  $("ed-tl").onclick = () => edTurn(-90);
  $("ed-tr").onclick = () => edTurn(90);
  $("ed-cmp").onclick = async () => {
    if (!ed) return;
    const from = ed.compare;
    ed.compare = !from;
    edLog(ed, "editor.compare", actedBy(), { from, to: ed.compare });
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
function edSay(m, bad, scanId = ed ? ed.id : NO_SCAN_LOG) {
  scanLogMessage("editor", m, scanId, bad);
  const el = $("ed-say");
  if (!el) return;
  el.textContent = m;
  el.classList.toggle("err", !!bad);
}
let edCtrlsLatestCall = 0;
async function edCtrls() {
  if (!ed) return;
  const e = ed,
    { number } = ed,
    thisCall = ++edCtrlsLatestCall;
  $("ed-title").textContent = ed.said + " · frame " + NN(number) + (ed.frame && ed.frame.name ? " " + ed.frame.name : "") +
    (ed.frame && ed.scan ? " · " + (ed.frame.ppi || ed.scan.ppi) + " ppi" : "") +
    (ed.layout ? " · " + ed.layout.columns + " × " + ed.layout.rows + " px" : "");
  $("ed-no").textContent = number;
  $("ed-tab").textContent = NN(number);
  if (!ed.frame) return;
  const v = await ft("editorView", { emulsion: ed.scan.emulsion, paper: ed.frame.paper, frame: ed.frame });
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
  printSlidersShow($("ed-keys"), f, { isBlackAndWhite: filmIsBlackAndWhite(ed.scan.emulsion), isDisabled: !on }, edSlide, edCopy);
  copyButtonShow($("ed-keys"), () => edCopyFacts(e), () => !on);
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
  $("ed-note").textContent = "film: the whole scan · noise reduction: in the JPEG (1:1)";
  edButtons();
}
function edButtons() {
  if (!ed || !$("ed-render")) return;
  $("ed-render").disabled = !ed.ready || !!vw.renderingFrameKey;
  $("ed-render").textContent = vw.renderingFrameKey === ed.id + "/" + ed.n ? "Developing…" : "Develop";
}

function edLogStart(id, scanEditedBefore) {
  if (scanEditedBefore === id || edIdWithLogStarted === id || !libWritable()) return;
  edIdWithLogStarted = id;
  scanLogStart(id, false);
  scanLogStartBlock(id);
}
async function edOpen(id, n, number) {
  edOpenedAt = location.hash;
  const by = actedBy();
  dragsOver();
  sliderForUpAndDownLetGo();
  edBuild();
  await edFlush();
  const scanEditedBefore = ed && ed.id,
    openGeneration = ++edLatestOpen,
    openStartedAt = performance.now(),
    logOpening = (fields) => {
      edLogStart(id, scanEditedBefore);
      edLog({ id }, "editor.opened", by, { frame: n, ...fields });
    },
    said = await scanInWords(id);
  if (openGeneration === edLatestOpen) {
    await ft("lookEnd").catch(() => {});
    await edKeptValuesSaved;
  }
  if (openGeneration !== edLatestOpen) {
    logOpening({ changed: false });
    return;
  }
  ed = { id, said, n, number, openGeneration, scan: null, frame: null, rawFile: null, layout: null, ready: false, dustState: "", dustError: null, compare: false,
         changesUnderWay: [], kept: {}, lastSavedOrNull: null };
  logOpening({});
  $("ed").hidden = false;
  $("lib").classList.add("editing");
  document.body.classList.add("rvon");
  edFit();
  for (const c of ["ed-a", "ed-b"]) $(c).width = $(c).height = 0;
  await edCtrls();
  logSay("editor", "open " + id + " frame " + number, id);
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
    await papersRead();
    const r = await scanRead(id),
      v = await vwCheck(r, n, null),
      s = r.scan,
      f = s.frames.find((x) => x.n === n);
    if (openGeneration !== edLatestOpen) return;
    ed.scan = s;
    ed.frame = f;
    edKeepAll(ed);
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
    const head = new Uint8Array(await raw.slice(0, await ft("dngHeadBytes")).arrayBuffer());
    const b = await ft.t("lookBegin", [head.buffer], await edRecipe(), head, raw.size);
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
        const mayDustRemovalRunHere = await developAsk();
        if (openGeneration !== edLatestOpen) return;
        ed.dustState = textForUser(e, ED_DUST_FAILED);
        ed.dustError = mayDustRemovalRunHere ? e : null;
      }
    }
    ed.printChoicesAccepted = edPrintChoices();
    ed.ready = true;
    logSay("editor", "frame " + number + " opened in " + Math.round(performance.now() - openStartedAt) + " ms" +
      (b.lookPpi ? " at " + b.lookPpi + " ppi" : "") + (f.dust ? ", dust " + ed.dustState : ""), id);
    const dustFailed = f.dust && ed.dustState !== "ok";
    edSay(dustFailed ? "dust removal: " + ed.dustState : "", dustFailed && ed.dustError);
  } catch (e) {
    if (openGeneration !== edLatestOpen) return;
    if (ed.dustState === "busy") ed.dustState = textForUser(e, ED_DUST_FAILED);
    logSay("editor", "frame " + number + ": open failed: " + ((e && e.message) || e), id);
    edSay("frame " + number + ": " + textForUser(e, "it could not be opened: open it again"), e);
  }
  await edCtrls();
  edRedraw();
}
async function edRecipe() {
  return { frame: ed.n, emulsion: ed.scan.emulsion, paper: ed.frame.paper, cmyd: ed.frame.cmyd.slice(), tone: ed.frame.tone.slice(),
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
      logSay("editor", frame.raw.file + ": short read at kept row " + kept + ": " + band.length + " of " + count * layout.rowBytes + " bytes", ed.id);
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
  const cleaner = await dustCleaner(look.columns, look.count, ed.layout.lookPpi, ed.id);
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

const edPrintChoices = () =>
  JSON.stringify([ed.scan.emulsion, ed.frame.paper, ed.frame.cmyd, ed.frame.tone, ed.frame.rotate]);
function edSettled(opened, change) {
  opened.changesUnderWay = opened.changesUnderWay.filter((other) => other !== change);
  const { topic, action, from, to } = change,
    isMade = !change.isUndone && (ed === opened || change.isSaved);
  if (!isMade) return action.notDone({ from: opened.kept[topic], to });
  opened.kept[topic] = to;
  action.done({ from, to, frames_losing_clicks: topic === "film.chosen" ? 0 : undefined });
}
const edIsInRecipe = ({ topic }) => topic !== "frame.noise_reduction";
function edRefused(opened, changes, refused) {
  const undone = [...new Set([...changes, ...opened.changesUnderWay])].filter(edIsInRecipe),
    isInTheRecord = undone.some((change) => change.isSaved),
    isMoreToSave = ed === opened && !changes.every(edIsInRecipe);
  for (const change of undone) Object.assign(change, { isUndone: true, isSaved: false });
  for (const change of changes) {
    if (!edIsInRecipe(change)) edSettled(opened, change);
    else change.action.notDone({ from: opened.kept[change.topic], to: change.to, refused });
  }
  opened.changesUnderWay = opened.changesUnderWay.filter((change) => !changes.includes(change));
  return isInTheRecord || isMoreToSave ? edSaveKept(opened) : null;
}
async function edChange(changes, by = actedBy(), dragOrNull = null) {
  const opened = ed;
  if (!opened) return;
  for (const change of changes)
    change.action = actionOrStepOfADrag(dragOrNull, opened.openGeneration, () => edActionBegun(opened, change.topic, by));
  if (!opened.ready) {
    for (const { topic, to, pressed, action } of changes) action.notDone({ from: opened.kept[topic], to, ...(opened.frame ? {} : pressed) });
    return;
  }
  for (const change of changes) {
    Object.assign(change, { from: edSettingOrUndefined(opened, change.topic), isSaved: false, isUndone: false });
    change.set(opened);
    opened.changesUnderWay.push(change);
  }
  const asked = edPrintChoices();
  try {
    await ft("lookSet", await edRecipe());
    if (!changes.some((change) => change.isUndone)) opened.printChoicesAccepted = asked;
  } catch (e) {
    const refusal = textForUser(e, "this change could not be made: nothing changed");
    if (ed === opened)
      [ed.scan.emulsion, ed.frame.paper, ed.frame.cmyd, ed.frame.tone, ed.frame.rotate] = JSON.parse(ed.printChoicesAccepted);
    const savingOrNull = edRefused(opened, changes, refusal);
    if (ed !== opened) return;
    await ft("lookSet", await edRecipe()).catch(() => {});
    await edCtrls();
    const isSaveFailedAndSaid = !!savingOrNull && !!savingOrNull.whyNotWritten;
    if (!isSaveFailedAndSaid) edSay(refusal, e);
    return;
  }
  for (const change of changes) {
    edSettled(opened, change);
    if (change.onAccepted && !change.isUndone) change.onAccepted();
  }
  if (ed !== opened) return;
  edSay("");
  const drawn = edCtrls();
  edSave();
  edRedraw();
  await drawn;
}
function edFilmPick(id) {
  const isPaperDropped = !!ed && !!ed.frame && !doesFilmPrintOn(id, ed.frame.paper);
  return edChange([edFilm(id), ...(isPaperDropped ? [edPaper("")] : [])]);
}
async function edReset() {
  const opened = ed,
    by = actedBy();
  if (!opened) return;
  if (!opened.ready) return edLogNotMade(opened, "frame.colour", by, PRINT_RESET.cmyd);
  const reset = await ft("printRules", "reset", "{}"),
    noise = edNoiseReduction(reset.detail),
    isToneToChange = !isSameValue(edSettingOrUndefined(opened, "frame.tone"), reset.tone),
    isColourToChange = !isSameValue(edSettingOrUndefined(opened, "frame.colour"), reset.cmyd),
    changes = isColourToChange || !isToneToChange ? [edColour(reset.cmyd)] : [],
    isDustToChange = () => !!opened.frame.dust !== reset.dust;
  if (edSettingOrUndefined(opened, noise.topic) !== noise.to) changes.unshift(noise);
  if (isToneToChange) changes.push(edTone(reset.tone));
  if (ed === opened) {
    if (!changes.includes(noise)) opened.frame.detail = reset.detail;
    await edChange(changes, by);
  } else {
    for (const { topic, to } of changes) edLogNotMade(opened, topic, by, to);
  }
  if (!isDustToChange()) return;
  if (ed === opened) await edDust(reset.dust, by);
  else edLogNotMade(opened, "frame.dust", by, reset.dust);
}
function edClick(cmydIndex, clicks) {
  const cmyd = ed && ed.frame ? ed.frame.cmyd.slice() : undefined;
  if (cmyd) cmyd[cmydIndex] += clicks;
  return edChange([edColour(cmyd, { clicks: [0, 1, 2, 3].map((index) => (index === cmydIndex ? clicks : 0)) })]);
}
function edSlide(list, at, value, dragOrNull) {
  const values = ed && ed.frame ? ed.frame[list].with(at, value) : undefined,
    change = list === "tone" ? edTone : edColour;
  return edChange([change(values, { step: sliderSaid(list, at, value) })], actedBy(), dragOrNull);
}
const edCopyFacts = ({ n, scan }) =>
  ({ n, frames: scan.frames.filter((f) => f.raw).map((f) => ({ n: f.n, cmyd: f.cmyd, tone: f.tone })) });
async function edCopy() {
  const opened = ed,
    by = actedBy();
  if (!opened || !opened.ready) return;
  dragsOver();
  try {
    const plan = await copyPlanUntilFactsHold(() => edCopyFacts(opened));
    if (ed !== opened) return;
    if (plan.why) {
      edSay(plan.why, true);
      return;
    }
    await edCopyTo(opened, plan, by);
  } catch (e) {
    edSay(textForUser(e, "the colour and tone could not be copied"), e, opened.id);
  }
}
async function edCopyTo(opened, { to, left }, by) {
  const copied = { cmyd: opened.frame.cmyd.slice(), tone: opened.frame.tone.slice() },
    before = opened.scan.frames.filter(({ n }) => to.includes(n)).map((frame) => ({ frame, cmyd: frame.cmyd, tone: frame.tone }));
  for (const { frame } of before) Object.assign(frame, copied);
  const saving = edWriteAfterOthers({ id: opened.id, to, copied });
  edCtrls();
  const isKept = await saving.p,
    outcome = isKept ? {} : { changed: false, refused: saving.whyNotWritten };
  for (const { frame, ...was } of before) {
    for (const [topic, list] of [["frame.colour", "cmyd"], ["frame.tone", "tone"]])
      if (!isSameValue(was[list], copied[list]))
        edLog(opened, topic, by, { frame: frame.n, from: was[list], to: copied[list], copied_from: opened.n, ...outcome });
    if (!isKept) Object.assign(frame, was);
  }
  if (ed !== opened) return;
  await edCtrls();
  if (isKept) edSay(copiedSaid(to.length, left));
}
const edTurn = (degrees) =>
  edChange([edRotation(ed && ed.frame ? (ed.frame.rotate + degrees + 360) % 360 : undefined, degrees)]);
async function edDust(on, by = actedBy()) {
  if (!ed) return;
  if (!ed.ready) return edLogNotMade(ed, "frame.dust", by, on);
  const from = !!ed.frame.dust;
  ed.frame.dust = on;
  edLogSetting(ed, "frame.dust", by, { from, to: on });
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
      edSay("dust removal: " + ed.dustState, e);
    }
    await drawn;
  }
  await edCtrls();
  edRedraw();
}
async function edNr(on) {
  const opened = ed,
    topic = "frame.noise_reduction",
    by = actedBy();
  if (!opened) return;
  if (!opened.ready) return edLogNotMade(opened, topic, by, on);
  const detail = await ft("printRules", "detail", JSON.stringify({ on }));
  if (ed !== opened) return edLogNotMade(opened, topic, by, on);
  const from = edSettingOrUndefined(opened, topic);
  opened.frame.detail = detail;
  edLogSetting(opened, topic, by, { from, to: edSettingOrUndefined(opened, topic) });
  edSave();
  const drawn = edCtrls();
  edSay("noise reduction " + (on ? "on" : "off") + ": seen in the JPEG once developed, at 1:1");
  await drawn;
}

let edPendingWrite = null,
  edWriteInFlight = null,
  edKeptValuesSaved = Promise.resolve();
const edSettingsOf = ({ id, n, scan, frame }) =>
  ({ id, n, emulsion: scan.emulsion, paper: frame.paper, cmyd: frame.cmyd.slice(), tone: frame.tone.slice(), rotate: frame.rotate, dust: frame.dust,
     detail: Object.assign({}, frame.detail) });
function edSave() {
  return edSaveAs(ed, edSettingsOf(ed));
}
function edSaveKept(opened) {
  const { kept } = opened,
    pending = edSaveAs(opened, { ...(ed === opened ? edSettingsOf(opened) : opened.lastSavedOrNull), emulsion: kept["film.chosen"],
                                 paper: kept["paper.chosen"], cmyd: kept["frame.colour"].slice(), tone: kept["frame.tone"].slice(), rotate: kept["frame.turned"] });
  edKeptValuesSaved = pending.p;
  return pending;
}
function edSaveAs(opened, want) {
  opened.lastSavedOrNull = want;
  opened.kept["frame.dust"] = !!want.dust;
  opened.kept["frame.noise_reduction"] = edNoiseReductionOf(want.detail);
  if (ed === opened) for (const change of opened.changesUnderWay) change.isSaved = !change.isUndone;
  return edWriteAfterOthers(want);
}
function edWriteAfterOthers(want) {
  const pendingIsOtherFrame = edPendingWrite && (edPendingWrite.want.id !== want.id || edPendingWrite.want.n !== want.n);
  if (pendingIsOtherFrame) edFlush();
  if (!edPendingWrite) {
    let resolveWritten;
    const pending = (edPendingWrite = { p: new Promise((r) => (resolveWritten = r)), resolveWritten, want });
    (edWriteInFlight ? edWriteInFlight.p : Promise.resolve()).then(() => edPendingWrite === pending && edFlush());
  }
  edPendingWrite.want = want;
  return edPendingWrite;
}
function edFlush() {
  const pending = edPendingWrite;
  const writtenBefore = edWriteInFlight ? edWriteInFlight.p : Promise.resolve(true);
  if (!pending) return writtenBefore;
  edPendingWrite = null;
  edWriteInFlight = pending;
  pending.p.then(() => edWriteInFlight === pending && (edWriteInFlight = null));
  writtenBefore.then(() => edWrite(pending.want)).then(() => pending.resolveWritten(true), (e) => {
    pending.whyNotWritten = (e && e.message) || String(e);
    edSay("not kept: " + textForUser(e, "this frame's settings could not be saved"), e, pending.want.id);
    pending.resolveWritten(false);
  });
  return pending.p;
}
const edWantedOfEachCopy = ({ id, to, copied }, { scan }) =>
  to.map((n) => {
    const frame = scan && scan.frames.find((f) => f.n === n);
    return frame ? { ...edSettingsOf({ id, n, scan, frame }), ...copied } : { n };
  });
async function edWrite(wanted) {
  await (scanWriteQueues.get(wanted.id) || Promise.resolve()).catch(() => {});
  let read = await scanRead(wanted.id);
  for (const want of wanted.copied ? edWantedOfEachCopy(wanted, read) : [wanted]) {
    const merged = await ft("editorMerge", { read, want });
    if (merged.why) throw new Error(merged.why);
    read = { ...read, scan: merged.scan };
  }
  await scanWrite(wanted.id, read.scan);
}

async function edRender() {
  if (!ed) return;
  dragsOver();
  const { id, n, openGeneration, ready } = ed,
    asked = edLog(ed, "develop.asked", actedBy(), { frame: n, changed: ready ? undefined : false });
  if (!ready) return;
  const settingsToWrite = edPendingWrite || edWriteInFlight;
  if (!(await edFlush())) {
    scanLog(id, "develop.failed", { frame: n, why: settingsToWrite.whyNotWritten }, [asked]);
    return;
  }
  await vwRender(id, n, (m, bad) => {
    if (ed && ed.openGeneration === openGeneration) edSay(m, bad);
  }, null, asked);
  const r = await scanRead(id).catch(() => null);
  if (!ed || ed.openGeneration !== openGeneration || !r || r.state !== "ok") return;
  const f = r.scan.frames.find((x) => x.n === n);
  if (f) ed.frame.out = f.out;
  await edCtrls();
}
function edStep(direction) {
  if (!ed) return;
  dragsOver();
  if (!ed.scan) {
    edLog(ed, "frame.picked", actedBy(), { from: ed.n, changed: false });
    return;
  }
  const framesWithRaw = ed.scan.frames.filter((x) => x.raw),
    index = framesWithRaw.findIndex((x) => x.n === ed.n) + direction,
    isThere = index >= 0 && index < framesWithRaw.length;
  edLog(ed, "frame.picked", actedBy(), { from: ed.n, to: isThere ? framesWithRaw[index].n : ed.n });
  if (isThere) edOpen(ed.id, framesWithRaw[index].n, framesWithRaw[index].number);
}
async function edClose() {
  if (!ed && (!$("ed") || $("ed").hidden)) return;
  dragsOver();
  if (ed) edLog(ed, "editor.closed", actedBy(), { frame: ed.n });
  edLatestOpen++;
  ed = null;
  edIdWithLogStarted = "";
  await edFlush();
  await ft("lookEnd").catch(() => {});
  $("ed").hidden = true;
  $("lib").classList.remove("editing");
  document.body.classList.remove("rvon");
  await edKeptValuesSaved;
  if (vwIsOnScreen()) vwShow();
}
function edKey(e) {
  if (!ed || !vwIsOnScreen() || $("ed").hidden || e.ctrlKey || e.metaKey || e.altKey) return;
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
  asActor("key", go);
}
