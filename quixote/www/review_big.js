// SPDX-License-Identifier: GPL-2.0-or-later
// The large view: the selected frame's print, its crop handles, 1:1.
// A part of the review screen: review.js lists the parts.
"use strict";

// the large view: the print in its box, the strip around it, the crop
let G = null,
  drag = null,
  bigPrint = null;
// the strip image the large view sits on
const stripImg = () =>
  (inv.on && inv.img) ||
  pvImg ||
  (lv.line && $("live").width > 1 ? $("live") : null);
// the large view's geometry for frame f turned r on image I, the
// engine's (qx_view.c): the view on the strip (x, y, w, h: the frame and
// a margin, within I), its turned size tw x th, scale k, the canvas's
// size (width, height), the print's edge, grab and least (a pointer's
// reach to an edge, a crop's least side) and the maps toScreen and
// toStrip (strip px <-> canvas px). Asked once per change of its inputs
// and kept: a pointer event maps its point at once, with no call.
const views = new Map();
// the view's inputs as the engine takes them (qx_view_input's order)
function viewIn(f, r, I) {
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
// the inputs as a key (-0 apart from 0: the engine tells them apart)
const viewKey = (a) =>
  a.map((v) => (Object.is(v, -0) ? "-0" : String(v))).join(" ");
// the view kept for inputs a, or undefined
const viewKept = (a) => views.get(viewKey(a));
// the view for inputs a: kept, else the engine's (then kept; a few at
// most: the selection's and its neighbours')
async function viewAsk(a) {
  const key = viewKey(a);
  if (views.has(key)) return views.get(key);
  const v = await ft("view", a);
  if (views.size >= 16) views.clear();
  views.set(key, v);
  return v;
}
const viewOf = (f, r, I) => viewAsk(viewIn(f, r, I));
// frame f's print edge in canvas px (drawBig's and prefetch's: one key)
const edgeOf = async (f) => (await viewOf(f, turnOf(f.n), stripImg())).edge;
let zoomBm = null;
async function drawBig(tok) {
  const c = $("big"),
    f = frame(sel);
  if (!f) {
    c.width = c.height = 0;
    c.style.width = c.style.height = "";
    return;
  }
  const dpr = devicePixelRatio,
    r = turnOf(f.n);
  // a print asked before the frame landed (or after it) is not drawn
  const was = landed.includes(f.n),
    moved = () => sel !== f.n || stale(tok) || landed.includes(f.n) !== was;
  if (zoomed) {
    const z = await printFor(f.n, 2e4, 0);
    if (moved()) {
      if (z) z.close();
      return;
    }
    // 1:1 prints are not cached: only the current one is held
    if (zoomBm && zoomBm !== z) zoomBm.close();
    bigPrint = zoomBm = z;
    if (!bigPrint) return;
    c.width = bigPrint.width;
    c.height = bigPrint.height;
    c.style.width = c.width / dpr + "px";
    c.style.height = c.height / dpr + "px";
    c.getContext("2d").drawImage(bigPrint, 0, 0);
    G = null;
    return;
  }
  const I = stripImg(),
    a = viewIn(f, r, I);
  // a view not kept is the engine's first (the old one stays meanwhile:
  // it is the one on screen); a draw moved on by then is a later one's
  let v = viewKept(a);
  if (!v) {
    v = await viewAsk(a);
    if (moved() || zoomed) return;
  }
  const { k, toScreen: on } = v;
  c.width = v.width;
  c.height = v.height;
  // its size on screen: the bed's, at most (the view fits it)
  c.style.width = c.width / dpr + "px";
  c.style.height = c.height / dpr + "px";
  G = v;
  const x = c.getContext("2d");
  x.fillStyle = BED;
  x.fillRect(0, 0, c.width, c.height);
  x.setTransform(1, 0, 0, 1, 0, 0);
  x.translate(on.toX, on.toY);
  x.rotate((r * Math.PI) / 180);
  x.scale(k, k);
  x.translate(-on.fromX, -on.fromY);
  // the frame from the strip bar stands in at once (turned with it); the
  // print at full size replaces it
  const B = drag ? drag.box : f;
  if (I) {
    x.globalAlpha = 0.4;
    x.drawImage(I, v.x, v.y, v.w, v.h, v.x, v.y, v.w, v.h);
    x.globalAlpha = 1;
    if (!bigPrint) x.drawImage(I, B.x, B.y, B.w, B.h, B.x, B.y, B.w, B.h);
  }
  x.setTransform(1, 0, 0, 1, 0, 0);
  const S = toScreen(B);
  if (!bigPrint) {
    const n = f.n,
      p = await printFor(n, v.edge);
    if (moved()) return;
    bigPrint = p;
  }
  if (bigPrint) x.drawImage(bigPrint, S.x, S.y, S.w, S.h);
  x.strokeStyle = started(f) && !rescan.has(f.n) ? SC.done : SC.confirmed;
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
// a point (x, y) through one of the view's maps (qx_view.c), in its
// order: to + m((x, y) - from) / by * scale
function mapPoint(T, x, y) {
  const u = (x - T.fromX) / T.by,
    v = (y - T.fromY) / T.by;
  return [
    T.toX + (u * T.m[0] + v * T.m[1]) * T.scale,
    T.toY + (u * T.m[2] + v * T.m[3]) * T.scale,
  ];
}
// strip px <-> canvas px through G (the turn about the view's centre):
// box b through map T, the box its corners span
const toScreen = (b) => mapBox(G.toScreen, b);
const toStrip = (S) => mapBox(G.toStrip, S);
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
  if (!G || !f) return;
  const [x, y] = cpos(e),
    S = toScreen(f),
    t = G.grab;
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
    mn = G.least;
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
async function onUp() {
  if (!drag) return;
  const d = drag,
    f = frame(sel);
  drag = null;
  if (!d.moved || !f) return drawBig();
  await crop(f, d.box);
}
// the large view printed again after a click or a turn: requests
// coalesce; one render at a time draws the latest state, the ones asked
// in between are never drawn; a render whose state is no longer wanted
// is thrown away (stale). Its promise: the render that draws this state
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
    } catch (e) {
      st(e.message, 1);
    } finally {
      render.busy = 0;
    }
  })());
}
async function toggleZoom() {
  preDrop();
  zoomed = !zoomed;
  $("bw").className = zoomed ? "z" : "";
  $("zm").textContent = zoomed ? "fit" : "1:1";
  bigPrint = null;
  await drawBig();
}
