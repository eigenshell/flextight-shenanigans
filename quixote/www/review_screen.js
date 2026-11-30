// SPDX-License-Identifier: GPL-2.0-or-later
// The review screen's markup and styles: the frame states' colours, the
// CSS and HTML put in once, the work area fitted to the screen.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
"use strict";

// a frame's state's colour: its box on the strip bar and its word beside
// the large view (pending: the ink)
const SC = {
  pending: "#f4f1ea",
  confirmed: "#ffd100",
  queued: "#5b95ff",
  scanning: "#ff8a00",
  done: "#35d46f",
  retry: "#ff3b30",
  skipped: "#8f8f8f",
};
// the image beds' fill (index.html's --bed)
const BED = "#161616";
// the review's work area (wide screens): the strip bar, the progress,
// the status (a fixed height, its own scroll: words coming and going
// never move the large view) and the large view on the left, the
// frame's panel down the right, all in one screen (--top: where it
// starts, fitWork); the jobs and the log under it. A phone: one column,
// as long as it is
const CSS = `#rv .work{display:grid;grid-template-columns:minmax(0,1fr) 340px;grid-template-rows:auto auto auto minmax(0,1fr);gap:10px 24px;height:calc(100dvh - var(--top,0px) - 14px);min-height:560px;margin-bottom:26px}
.work>.bar{grid-area:1/1}.work>.prog{grid-area:2/1;margin:0;height:14px}.work>.sts{grid-area:3/1;min-width:0;height:88px;overflow:auto}.work>#bw{grid-area:4/1}
.work>aside{grid-area:1/2/5/3;align-self:start;max-height:100%;display:flex;flex-direction:column;padding:30px 10px 10px 14px}.pan{overflow:auto;min-height:0;padding:0 4px 6px 0}
#rv .bar{background:var(--bed);border:var(--b);border-block:12px solid var(--bed2);box-shadow:var(--s);padding:8px 0}
.sw{position:relative}#live{display:block;width:100%;height:auto;max-height:140px;object-fit:contain;cursor:pointer;image-rendering:auto;touch-action:none}
#marks{position:absolute;inset:0;width:100%;height:100%;object-fit:contain;pointer-events:none}
.prog{margin:18px 0 14px;height:26px;border:var(--b);background:var(--plate);overflow:hidden}
.prog div{height:100%;width:0;border-right:var(--b);background:repeating-linear-gradient(-45deg,${SC.scanning} 0 10px,var(--yel) 10px 20px) 0 0/28px 28px;transition:width .3s}
#rv:has(#stop:enabled) #pb{animation:p 1s linear infinite}@keyframes p{to{background-position:28px 0}}
#rv .st{flex:1;min-height:1.4em}
.stop:enabled{background:var(--red);color:#fff}.ok{background:${SC.done}}
#fz{display:block;width:240px;height:64px;border:var(--b)}
${Object.entries(SC)
  .map(([k, c]) => "." + k.split(" ")[0] + "{--c:" + c + "}")
  .join("")}
.tag{display:inline-block;font:700 11px var(--m);background:var(--c,var(--plate));border:2px solid var(--ink);padding:1px 6px;text-transform:uppercase}
#bw{background:var(--bed);border:var(--b);box-shadow:var(--s);overflow:hidden;min-height:0;display:flex;align-items:center;justify-content:center}#bw.z{display:block;overflow:auto}
#big{max-width:100%;vertical-align:top;touch-action:none;flex:none}#bw.z #big{max-width:none}
aside{box-shadow:8px 8px 0 var(--blue);margin:0}aside .row{margin-top:10px}#fds:empty{display:none}#fds{margin:8px 0 0}
.n{display:grid;grid-template-columns:auto minmax(0,1fr);gap:4px 12px;align-items:end;justify-items:start;border-bottom:3px dashed #0003;padding-bottom:8px}#fno{font:900 60px/.9 var(--d);grid-row:span 2}
#rv aside #name{font-size:15px;letter-spacing:.04em;min-height:36px;padding:4px 8px}
.k{display:grid;grid-template-columns:22px 3em 1fr 44px 44px;gap:8px;align-items:center;padding:6px 0;border-bottom:3px dashed #0002}
.k i{font:900 22px var(--d)}.k button{padding:0}
kbd{font:700 10px var(--m);background:var(--yel);color:var(--ink);border:2px solid var(--ink);padding:0 3px;margin-right:3px;white-space:nowrap;text-transform:none}
.acts{display:grid;grid-template-columns:1fr 1fr 1.3fr 1fr}.acts button{display:flex;flex-direction:column;align-items:center;gap:3px;padding:6px 2px}
@media (hover:none){.k span,.acts kbd{visibility:hidden}}
pre{white-space:pre-wrap;word-break:break-all;max-height:240px;overflow:auto;background:var(--bed);color:#eee;border:var(--b);padding:8px;font-size:12px}
details{color:var(--dim);font-size:12px;margin-top:12px}
#toast{position:fixed;right:16px;bottom:16px;left:108px;max-width:480px;margin-left:auto;background:var(--ink);color:var(--paper);box-shadow:8px 8px 0 var(--red);padding:10px 14px;display:flex;justify-content:space-between;align-items:center;gap:10px;z-index:5}
#toast :focus-visible{outline-color:var(--yel)}
dialog{background:var(--paper);color:var(--ink);border:var(--b);box-shadow:12px 12px 0 var(--ink);padding:18px;max-width:min(92vw,420px)}dialog::backdrop{background:#0006}
#km{position:fixed;inset:10% 10% auto;background:var(--plate);border:var(--b);box-shadow:var(--s);padding:14px;z-index:6;max-height:80vh;overflow:auto}
#km td{padding:3px 10px 3px 0;border:0}
@media (min-width:701px){#rv aside :is(button,select){min-height:36px}#rv .k button{min-height:34px}#rv aside label{min-height:30px;border:0;gap:6px}#rv aside .row{margin-top:8px;gap:4px 14px}#rv .k{padding:3px 0}#rv .acts button{padding:3px 2px}}
@media (max-width:700px){#rv .work{display:block;height:auto;min-height:0}.work>*{margin-bottom:14px}.work>.prog{margin:18px 0 14px;height:26px}.work>aside{max-height:none}.work>.sts{height:auto;overflow:visible}.pan{overflow:visible}#bw{display:block;text-align:center}#bw.z{max-height:80vh;text-align:left}#toast{left:16px}}`;
const HTML = `<div class="work" id="rvw"><div class="bar"><div class="sw"><canvas id="live" width="1" height="1" aria-label="the strip"></canvas><canvas id="marks" width="1" height="1"></canvas></div></div>
<div class="prog"><div id="pb"></div></div>
<div class="sts"><div class="row"><span class="st" id="rst"></span><span class="note" id="bat"></span><span class="note" id="dsr" role="status" hidden></span><button id="dsc" hidden>Cancel</button><button id="inv" aria-pressed="false" disabled title="the whole strip printed (its own balance, over what has come so far)">Invert</button><button id="clr" hidden>Clear queue</button><button id="alw" hidden>Allow the folder and go on</button><button id="again" hidden>Preview again</button><button id="stop" class="stop" disabled>Stop</button></div>
<div class="note"><span id="gridn"></span></div>
<div class="note" id="qsw" role="status" aria-live="polite"></div>
<canvas id="fz" hidden></canvas></div>
<div id="bw"><canvas id="big" width="0" height="0"></canvas></div>
<aside><h2><em id="ftab">—</em>Frame</h2><div class="pan"><div class="n"><b id="fno">—</b><span id="fst" class="tag"></span><input id="name" aria-label="Frame name" spellcheck="false" autocomplete="off"></div>
<div class="row"><select id="pfilm" aria-label="Film" title="the film stock the strip prints as"></select><select id="ppaper" aria-label="Paper" title="the paper the strip prints on"></select></div>
<div id="keys"></div>
<div class="row"><button id="tl" title="turn left">↺</button><button id="tr" title="turn right">↻</button><button id="zm" title="zoom 1:1 / fit">1:1</button><select id="fppi" aria-label="Frame resolution"></select></div>
<div class="row"><label class="note"><input type="checkbox" id="fpk"> Focus peek</label><label class="note"><input type="checkbox" id="fdust"> Dust removal</label><label class="note"><input type="checkbox" id="fnr"> Noise reduction</label></div>
<p class="note" id="fds" role="status"></p>
<div class="row acts"><button id="prev" aria-label="previous frame">‹<kbd></kbd></button><button id="skip">Skip<kbd></kbd></button><button id="ok" class="ok">Confirm<kbd></kbd></button><button id="next" aria-label="next frame">›<kbd></kbd></button></div>
<div class="row acts"><button id="sp">Split<kbd></kbd></button><button id="mg">Merge<kbd></kbd></button><button id="un">Undo<kbd></kbd></button><button id="rd">Redo<kbd></kbd></button></div>
<p class="note"><a href="#" id="kh">keys (?)</a></p></div></aside></div>
<section><h2><em>J</em>Jobs</h2><table id="jobs"></table></section><div id="fmw" class="note err" style="white-space:pre-line"></div>
<details><summary>Log</summary><pre id="log"></pre></details>
<div id="toast" hidden><span id="tt"></span><button id="tc">Cancel</button></div>
<dialog id="dlg"><p id="dq"></p><div class="row"><button id="dr">Rescan (R)</button><button id="dk">Keep old crop (K)</button><button id="dx">Cancel (Esc)</button></div></dialog>
<div id="km" hidden></div>`;
// the work area in one screen (CSS: wider than a phone): the large view
// fills its bed; a phone's bed is as tall as its print
const wideView = () => !matchMedia("(max-width:700px)").matches;
// the work area's top on the page (--top: its height is the rest of the
// screen), measured again when the header above it changes
function fitWork() {
  const w = $("rvw");
  if (w) w.style.setProperty("--top", Math.round(w.getBoundingClientRect().top + scrollY) + "px");
}
