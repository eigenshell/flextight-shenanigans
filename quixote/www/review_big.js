// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

let bigView = null,
  drag = null,
  bigPrint = null;
const stripImg = () =>
  (invOn() && invAvailable() && inv.img) ||
  pvImg ||
  (liveBar.line && $("live").width > 1 ? $("live") : null);
const viewsByInputKey = new Map(),
  VIEWS_KEPT_MAX = 16;
function viewInputsInEngineOrder(f, r, I) {
  const b = $("bw"),
    wide = wideView();
  return [
    f.x,
    f.y,
    f.w,
    f.h,
    r,
    I ? 1 : 0,
    I ? I.naturalWidth || I.width : 0,
    I ? I.naturalHeight || I.height : 0,
    b.clientWidth,
    wide ? b.clientHeight : 0,
    innerHeight,
    wide ? 1 : 0,
    devicePixelRatio,
  ];
}
const numberKeyKeepingMinusZero = (v) => (Object.is(v, -0) ? "-0" : String(v));
const viewKey = (a) => a.map(numberKeyKeepingMinusZero).join(" ");
const viewKept = (a) => viewsByInputKey.get(viewKey(a));
async function viewAsk(a) {
  const key = viewKey(a);
  if (viewsByInputKey.has(key)) return viewsByInputKey.get(key);
  const v = await ft("view", a);
  if (viewsByInputKey.size >= VIEWS_KEPT_MAX) viewsByInputKey.clear();
  viewsByInputKey.set(key, v);
  return v;
}
const viewOf = (f, r, I) => viewAsk(viewInputsInEngineOrder(f, r, I));
const edgeOf = async (f) => (await viewOf(f, turnOf(f.n), stripImg())).edge;
let heldZoomPrint = null;
async function drawBig(tok) {
  const n = sel;
  let why = "";
  try {
    await drawSelectedFrame(tok);
    if (bigPrint && pvNrErr.has(n)) why = "noise reduction on the preview: " + pvNrErr.get(n);
  } catch (e) {
    why = textForUser(e, "the frame could not be drawn: reload the page");
  }
  if (n === sel && !stale(tok)) $("bigwhy").textContent = why;
}
async function drawSelectedFrame(tok) {
  const c = $("big"),
    f = frame(sel);
  if (!f) {
    c.width = c.height = 0;
    c.style.width = c.style.height = "";
    return;
  }
  const dpr = devicePixelRatio,
    r = turnOf(f.n);
  const landedWhenAsked = framesWithDngInLibrary.includes(f.n),
    moved = () => sel !== f.n || stale(tok) || framesWithDngInLibrary.includes(f.n) !== landedWhenAsked;
  if (zoomed) {
    const z = await printFor(f.n, 2e4, 0);
    if (moved()) {
      if (z) z.close();
      return;
    }
    if (heldZoomPrint && heldZoomPrint !== z) heldZoomPrint.close();
    bigPrint = heldZoomPrint = z;
    if (!bigPrint) return;
    c.width = bigPrint.width;
    c.height = bigPrint.height;
    c.style.width = c.width / dpr + "px";
    c.style.height = c.height / dpr + "px";
    c.getContext("2d").drawImage(bigPrint, 0, 0);
    bigView = null;
    return;
  }
  const I = stripImg(),
    a = viewInputsInEngineOrder(f, r, I);
  let v = viewKept(a);
  if (!v) {
    v = await viewAsk(a);
    if (moved() || zoomed) return;
  }
  const { k, toScreen: on } = v;
  c.width = v.width;
  c.height = v.height;
  c.style.width = c.width / dpr + "px";
  c.style.height = c.height / dpr + "px";
  bigView = v;
  const x = c.getContext("2d");
  x.fillStyle = BED_FILL_COLOUR;
  x.fillRect(0, 0, c.width, c.height);
  x.setTransform(1, 0, 0, 1, 0, 0);
  x.translate(on.toX, on.toY);
  x.rotate((r * Math.PI) / 180);
  x.scale(k, k);
  x.translate(-on.fromX, -on.fromY);
  const B = drag ? drag.box : f;
  if (I) {
    x.globalAlpha = 0.4;
    x.drawImage(I, v.x, v.y, v.w, v.h, v.x, v.y, v.w, v.h);
    x.globalAlpha = 1;
    if (!bigPrint || drag) x.drawImage(I, B.x, B.y, B.w, B.h, B.x, B.y, B.w, B.h);
  }
  x.setTransform(1, 0, 0, 1, 0, 0);
  const S = toScreen(B),
    printAt = toScreen(f);
  if (!bigPrint) {
    const n = f.n,
      p = await printFor(n, v.edge);
    if (moved()) return;
    bigPrint = p;
  }
  if (bigPrint) {
    x.save();
    x.beginPath();
    x.rect(S.x, S.y, S.w, S.h);
    x.clip();
    x.drawImage(bigPrint, printAt.x, printAt.y, printAt.w, printAt.h);
    x.restore();
  }
  x.strokeStyle = started(f) && !rescan.has(f.n) ? FRAME_STATE_COLOURS.done : FRAME_STATE_COLOURS.confirmed;
  x.lineWidth = 2 * dpr;
  x.strokeRect(S.x, S.y, S.w, S.h);
  x.fillStyle = x.strokeStyle;
  const h = 7 * dpr;
  for (const [px, py] of [
    [0, 0],
    [0.5, 0],
    [1, 0],
    [0, 0.5],
    [1, 0.5],
    [0, 1],
    [0.5, 1],
    [1, 1],
  ])
    x.fillRect(S.x + px * S.w - h / 2, S.y + py * S.h - h / 2, h, h);
}
function mapPoint(T, x, y) {
  const u = (x - T.fromX) / T.by,
    v = (y - T.fromY) / T.by;
  return [
    T.toX + (u * T.m[0] + v * T.m[1]) * T.scale,
    T.toY + (u * T.m[2] + v * T.m[3]) * T.scale,
  ];
}
const toScreen = (b) => mapBox(bigView.toScreen, b);
const toStrip = (S) => mapBox(bigView.toStrip, S);
function mapBox(T, b) {
  const p = [mapPoint(T, b.x, b.y), mapPoint(T, b.x + b.w, b.y + b.h)];
  return {
    x: Math.min(p[0][0], p[1][0]),
    y: Math.min(p[0][1], p[1][1]),
    w: Math.abs(p[1][0] - p[0][0]),
    h: Math.abs(p[1][1] - p[0][1]),
  };
}
function cpos(e) {
  const c = $("big"),
    r = c.getBoundingClientRect();
  return [
    ((e.clientX - r.left) * c.width) / r.width,
    ((e.clientY - r.top) * c.height) / r.height,
  ];
}
function onDown(e) {
  const f = frame(sel);
  if (!bigView || !f) return;
  const [x, y] = cpos(e),
    S = toScreen(f),
    t = bigView.grab;
  const L = Math.abs(x - S.x) < t,
    R = Math.abs(x - S.x - S.w) < t,
    T = Math.abs(y - S.y) < t,
    B = Math.abs(y - S.y - S.h) < t,
    inside = x > S.x && x < S.x + S.w && y > S.y && y < S.y + S.h;
  if (!(L || R || T || B || inside)) return;
  drag = {
    L,
    R,
    T,
    B,
    move: !(L || R || T || B),
    x0: x,
    y0: y,
    S0: S,
    box: { x: f.x, y: f.y, w: f.w, h: f.h },
  };
  $("big").setPointerCapture(e.pointerId);
}
function onMove(e) {
  if (!drag) return;
  const [x, y] = cpos(e),
    dx = x - drag.x0,
    dy = y - drag.y0,
    S = Object.assign({}, drag.S0),
    mn = bigView.least;
  if (drag.move) {
    S.x += dx;
    S.y += dy;
  } else {
    if (drag.L) {
      S.x += Math.min(dx, S.w - mn);
      S.w -= Math.min(dx, S.w - mn);
    }
    if (drag.R) S.w = Math.max(mn, S.w + dx);
    if (drag.T) {
      S.y += Math.min(dy, S.h - mn);
      S.h -= Math.min(dy, S.h - mn);
    }
    if (drag.B) S.h = Math.max(mn, S.h + dy);
  }
  drag.box = toStrip(S);
  drag.moved = 1;
  drawBig();
}
const SIDES_CLOCKWISE = ["top", "right", "bottom", "left"];
function draggedEdge({ L, R, T, B, move }, turnedDeg) {
  if (move) return "whole";
  const isDragged = [T, R, B, L],
    onTheStrip = SIDES_CLOCKWISE.filter((_, at) => isDragged[(at + turnedDeg / 90) % 4]);
  return ["top", "bottom", "left", "right"].filter((side) => onTheStrip.includes(side)).join(" ");
}
async function onUp() {
  if (!drag) return;
  const d = drag,
    f = frame(sel);
  drag = null;
  if (!d.moved || !f) return drawBig();
  await crop(f, d.box, draggedEdge(d, turnOf(f.n)));
}
let render = { want: 0, busy: 0, done: Promise.resolve() };
const stale = (tok) => tok !== undefined && tok !== render.want;
function redraw() {
  render.want++;
  if (render.busy) return render.done;
  render.busy = 1;
  return (render.done = (async () => {
    try {
      for (let done = -1; done !== render.want; ) {
        done = render.want;
        bigPrint = null;
        await drawBig(done);
      }
    } finally {
      render.busy = 0;
    }
  })());
}
const zoomSaid = () => (zoomed ? "1:1" : "fit");
async function toggleZoom() {
  preDrop();
  const from = zoomSaid();
  zoomed = !zoomed;
  actionTaken("view.zoom").done({ from, to: zoomSaid() });
  $("bw").className = zoomed ? "z" : "";
  $("zm").textContent = zoomed ? "fit" : "1:1";
  bigPrint = null;
  await drawBig();
}
