// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const FRAME_STATE_COLOURS = {
  pending: "#f4f1ea",
  confirmed: "#ffd100",
  queued: "#5b95ff",
  scanning: "#ff8a00",
  done: "#35d46f",
  retry: "#ff3b30",
  skipped: "#8f8f8f",
};
const BED_FILL_COLOUR = "#161616";
const REVIEW_CSS = `#rv .work{display:grid;grid-template-columns:minmax(0,1fr) 340px;grid-template-rows:auto auto auto minmax(0,1fr);gap:8px 20px;min-height:max(480px,calc(100dvh - var(--top,0px) - 12px));margin-bottom:26px}
.work>.bar{grid-area:1/1}.work>.pr{grid-area:2/1}.work>.sts{grid-area:3/1;min-width:0}.work>#bw{grid-area:4/1}
.work>aside{grid-area:1/2/5/3;align-self:start;display:flex;flex-direction:column;padding:30px 10px 10px 14px}.pan{min-height:0;min-width:0}
#rv .bar{background:var(--bed);border:var(--b);border-bottom-width:10px;border-bottom-color:var(--bed2);box-shadow:var(--s);padding:0 0 6px}
#flab{position:relative;height:22px;background:var(--bed2);margin-bottom:6px}.fl{position:absolute;top:2px;translate:-50% 0;font:700 12px/16px var(--m);padding:0 6px;background:var(--c);color:var(--ink);border:1px solid #000;cursor:pointer;white-space:nowrap}.fl.on{outline:2px solid #fff;outline-offset:1px}
.sw{position:relative}#live{display:block;width:100%;height:auto;max-height:28vh;object-fit:contain;cursor:pointer;image-rendering:auto;touch-action:none}#live[width="1"]{aspect-ratio:7}
#marks{position:absolute;inset:0;width:100%;height:100%;object-fit:contain;pointer-events:none}
.pr{display:flex;gap:12px;align-items:center}.pr .prog{flex:1;margin:0;height:14px}
.prog{margin:18px 0 14px;height:26px;border:var(--b);background:var(--plate);overflow:hidden}
.prog div{height:100%;width:0;border-right:var(--b);background:repeating-linear-gradient(-45deg,${FRAME_STATE_COLOURS.scanning} 0 10px,var(--yel) 10px 20px) 0 0/28px 28px;transition:width .3s}
#rv:has(#stop:enabled) #pb{animation:p 1s linear infinite}@keyframes p{to{background-position:28px 0}}
#rv .st{flex:1;min-height:1.4em}#rv .sts .row{gap:4px 12px}.sts select{flex:none;max-width:100%}
.stop:enabled{background:var(--red);color:#fff}.ok:enabled{background:${FRAME_STATE_COLOURS.done}}
#fz{display:block;width:240px;height:64px;border:var(--b)}
${Object.entries(FRAME_STATE_COLOURS)
  .map(([k, c]) => "." + k.split(" ")[0] + "{--c:" + c + "}")
  .join("")}
.tag{display:inline-block;font:700 11px var(--m);background:var(--c,var(--plate));border:2px solid var(--ink);padding:1px 6px;text-transform:uppercase}.tag:empty{visibility:hidden}
#bw{position:relative;background:var(--bed);border:var(--b);box-shadow:var(--s);overflow:hidden;min-height:0;contain:size;display:flex;align-items:center;justify-content:center}#bw.z{display:block;overflow:auto}
#big{max-width:100%;vertical-align:top;touch-action:none;flex:none}#bw.z #big{max-width:none}
#bigwhy{position:absolute;inset:auto 0 0;margin:0;min-height:0;background:var(--paper);pointer-events:none}
aside{box-shadow:8px 8px 0 var(--blue);margin:0}aside .row{margin-top:10px}#fds:empty{display:none}#fds{margin:8px 0 0}
.n{display:grid;grid-template-columns:auto minmax(0,1fr);gap:4px 12px;align-items:end;justify-items:start;border-bottom:3px dashed #0003;padding-bottom:6px}#fno{font:900 44px/.9 var(--d);grid-row:span 2}
#rv aside #name{font-size:15px;letter-spacing:.04em;min-height:36px;padding:4px 8px}
#keys{margin-top:8px}#rv aside .row:has(#pfilm) select{flex:1 0 100%}
kbd{font:700 10px var(--m);background:var(--yel);color:var(--ink);border:2px solid var(--ink);padding:0 3px;margin-right:3px;white-space:nowrap;text-transform:none}
.acts{display:grid;grid-template-columns:repeat(4,minmax(0,1fr))}.acts button{display:flex;flex-direction:column;align-items:center;gap:3px;padding:6px 2px}#rv .acts.step{grid-template-columns:48px minmax(0,1fr) minmax(0,1.5fr) 48px}
.ctl{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1fr);gap:10px;margin-top:10px}.ctl>.full{grid-column:1/-1}.ctl .tog{font-size:10px;padding:2px 8px;white-space:nowrap;overflow:hidden}
#rv .ctl [aria-pressed=true]:not(:disabled,.greyed){translate:none;box-shadow:4px 4px 0 var(--ink)}#rv .ctl .greyed{cursor:pointer}
.seg{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1fr);border:var(--b);box-shadow:4px 4px 0 var(--ink)}.seg:has(:disabled){box-shadow:none}#rv .seg button{border:0;box-shadow:none;translate:none}#rv .seg button+button{border-left:var(--b)}
.est{display:flex;align-items:baseline;justify-content:flex-end;gap:8px;margin:14px 0 0;padding-top:8px;border-top:3px dashed #0002}.est span{font:700 11px var(--m);text-transform:uppercase;color:var(--dim)}#fest{font:900 24px/1 var(--d);letter-spacing:.03em}#fest.na{color:var(--dim)}
@media (hover:none){.acts kbd{visibility:hidden}}


#toast{position:fixed;right:16px;bottom:16px;left:108px;max-width:480px;margin-left:auto;background:var(--ink);color:var(--paper);box-shadow:8px 8px 0 var(--red);padding:10px 14px;display:flex;justify-content:space-between;align-items:center;gap:10px;z-index:5}
#toast :focus-visible{outline-color:var(--yel)}
dialog{background:var(--paper);color:var(--ink);border:var(--b);box-shadow:12px 12px 0 var(--ink);padding:18px;max-width:min(92vw,420px)}dialog::backdrop{background:#0006}
#rv.slim :is(#keys,#fdust,#fnr,#fgap),#rv.slim .row:has(#pfilm){display:none}
#km{position:fixed;inset:4% 6% auto;background:var(--plate);border:var(--b);box-shadow:var(--s);padding:12px;z-index:6;columns:2 300px}
#km .row{column-span:all}#km table{display:contents}#km tr{display:block;break-inside:avoid}#km td{padding:1px 10px 1px 0;border:0}
#jobs td button{margin-left:10px}.row:has(>#retryall[hidden]){display:none}
@media (min-width:701px){#jobs button,#retryall{min-height:26px;padding:1px 10px}#rv :is(.pr,.sts) :is(button,select){min-height:30px;padding:2px 12px}#rv aside :is(button,select){min-height:34px}#rv aside .row{margin-top:6px;gap:6px 10px}#rv .acts{gap:8px}#rv .acts button{padding:3px 2px}}
@media (max-width:700px){#jobs td:nth-child(2){overflow-wrap:anywhere}#jobs td:nth-child(3){white-space:nowrap}#jobs button,#retryall{min-height:44px}#rv .work{display:block;height:auto;min-height:0}.work>*{margin-bottom:14px}#bw{display:block;text-align:center;contain:none}#bw.z{max-height:80vh;text-align:left}#toast{left:16px}}`;
const REVIEW_HTML = `<div class="work" id="rvw"><div class="bar"><div id="flab"></div><div class="sw"><canvas id="live" width="1" height="1" aria-label="the strip"></canvas><canvas id="marks" width="1" height="1"></canvas></div></div>
<div class="pr"><div class="prog"><div id="pb"></div></div><button id="stop" class="stop" disabled>Stop</button></div>
<div class="sts"><div class="row"><span class="st" id="rst"></span><span class="note" id="jobLeft"></span><span class="note" id="dsr" role="status" hidden></span><button id="dsc" hidden>Cancel</button><button id="clr" hidden>Clear queue</button><button id="alw" hidden>Allow the folder and go on</button><select id="againholder" aria-label="Holder" hidden></select><button id="again" hidden>Retry preview</button><span class="note" id="qsw" role="status" aria-live="polite"></span></div>
<canvas id="fz" hidden></canvas></div>
<div id="bw"><canvas id="big" width="0" height="0"></canvas><p id="bigwhy" class="note err" role="status"></p></div>
<aside><h2><em id="ftab">—</em>Frame</h2><div class="pan"><div class="n"><b id="fno">—</b><span id="fst" class="tag"></span><input id="name" aria-label="Frame name" spellcheck="false" autocomplete="off"></div>
<div class="row"><select id="pfilm" aria-label="Film" title="the film stock the strip prints as"></select><select id="ppaper" aria-label="Paper" title="the paper this frame prints on"></select></div>
<div id="keys"></div>
<div class="row"><button id="tl" title="turn left">↺</button><button id="tr" title="turn right">↻</button><button id="zm" title="zoom 1:1 / fit">1:1</button><select id="fppi" aria-label="Frame resolution"></select></div>
<div class="ctl"><div class="seg full" role="group" aria-label="Fast or Dmax"><button id="ffast" aria-pressed="false">Fast</button><button id="fdmax" aria-pressed="true">Dmax</button></div><button class="tog" id="fprobe" aria-pressed="false">Probe focus</button><span id="fgap" aria-hidden="true"></span><button class="tog" id="fdust" aria-pressed="false">Dust removal</button><button class="tog" id="fnr" aria-pressed="false">Noise reduction</button></div>
<p class="note" id="fds" role="status"></p>
<p class="est"><span>est</span><b id="fest" class="na">—</b></p>
<div class="row acts step"><button id="prev" aria-label="previous frame">‹<kbd></kbd></button><button id="skip">Skip<kbd></kbd></button><button id="ok" class="ok">Confirm<kbd></kbd></button><button id="next" aria-label="next frame">›<kbd></kbd></button></div>
<div class="row acts"><button id="sp">Split<kbd></kbd></button><button id="mg">Merge<kbd></kbd></button><button id="un">Undo<kbd></kbd></button><button id="rd">Redo<kbd></kbd></button></div>
<p class="note"><a href="#" id="kh">keys (?)</a></p></div></aside></div>
<section><h2>Jobs</h2><div class="row"><button id="retryall" hidden>Retry all failed</button></div><table id="jobs"></table></section><div id="fmw" class="note err" style="white-space:pre-line"></div>
<div id="toast" hidden><span id="tt"></span><button id="tc">Cancel</button></div>
<dialog id="dlg"><p id="dq"></p><div class="row"><button id="dr">Rescan (R)</button><button id="dk">Keep old crop (K)</button><button id="dx">Cancel (Esc)</button></div></dialog>
<div id="km" hidden></div>`;
const wideView = () => !matchMedia("(max-width:700px)").matches;
function fitWork() {
  const w = $("rvw");
  if (w) w.style.setProperty("--top", Math.round(w.getBoundingClientRect().top + scrollY) + "px");
}
