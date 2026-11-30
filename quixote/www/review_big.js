// SPDX-License-Identifier: GPL-2.0-or-later
// The large view: the selected frame's print, its crop handles, 1:1.
// A part of the review screen (review.js lists them); index.html loads
// it deferred, sharing its globals ($, ft, api, cur, ...) and the other
// parts'.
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
// the large view's geometry for frame f turned r on image I: the view V
// (the frame and a margin, within I), its turned size tw x th, scale k
function viewOf(f, r, I) {
  const m = 0.12 * Math.max(f.w, f.h),
    iw = I ? I.naturalWidth || I.width : f.x + f.w + m,
    ih = I ? I.naturalHeight || I.height : f.y + f.h + m,
    V = { x: Math.max(0, f.x - m), y: Math.max(0, f.y - m) };
  V.w = Math.min(iw, f.x + f.w + m) - V.x;
  V.h = Math.min(ih, f.y + f.h + m) - V.y;
  const dpr = devicePixelRatio,
    tw = r % 180 ? V.h : V.w,
    th = r % 180 ? V.w : V.h,
    CW = Math.round($("bw").clientWidth * dpr),
    CH = Math.round((wideView() ? $("bw").clientHeight : Math.min(innerHeight * 0.66, 640)) * dpr);
  return { V, tw, th, k: Math.min(CW / tw, CH / th) };
}
// frame f's print edge in canvas px (drawBig's and prefetch's: one key)
const edgeOf = (f) =>
  Math.round(viewOf(f, turnOf(f.n), stripImg()).k * Math.max(f.w, f.h));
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
    { V, tw, th, k } = viewOf(f, r, I);
  c.width = Math.round(tw * k);
  c.height = Math.round(th * k);
  // its size on screen: the bed's, at most (viewOf fits it)
  c.style.width = c.width / dpr + "px";
  c.style.height = c.height / dpr + "px";
  G = {
    k,
    r,
    cx: c.width / 2,
    cy: c.height / 2,
    vx: V.x + V.w / 2,
    vy: V.y + V.h / 2,
    dpr,
  };
  const x = c.getContext("2d");
  x.fillStyle = BED;
  x.fillRect(0, 0, c.width, c.height);
  x.setTransform(1, 0, 0, 1, 0, 0);
  x.translate(G.cx, G.cy);
  x.rotate((r * Math.PI) / 180);
  x.scale(k, k);
  x.translate(-G.vx, -G.vy);
  // the frame from the strip bar stands in at once (turned with it); the
  // print at full size replaces it
  const B = drag ? drag.box : f;
  if (I) {
    x.globalAlpha = 0.4;
    x.drawImage(I, V.x, V.y, V.w, V.h, V.x, V.y, V.w, V.h);
    x.globalAlpha = 1;
    if (!bigPrint) x.drawImage(I, B.x, B.y, B.w, B.h, B.x, B.y, B.w, B.h);
  }
  x.setTransform(1, 0, 0, 1, 0, 0);
  const S = toScreen(B);
  if (!bigPrint) {
    const n = f.n,
      p = await printFor(n, edgeOf(f));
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
// strip px <-> canvas px through G (rotation r about the view's centre)
function rot(dx, dy, deg) {
  const a = (deg * Math.PI) / 180,
    c = Math.round(Math.cos(a)),
    s = Math.round(Math.sin(a));
  return [dx * c - dy * s, dx * s + dy * c];
}
function toScreen(b) {
  const p = [
    [b.x, b.y],
    [b.x + b.w, b.y + b.h],
  ].map(([x, y]) => {
    const [u, v] = rot(x - G.vx, y - G.vy, G.r);
    return [G.cx + u * G.k, G.cy + v * G.k];
  });
  return {
    x: Math.min(p[0][0], p[1][0]),
    y: Math.min(p[0][1], p[1][1]),
    w: Math.abs(p[1][0] - p[0][0]),
    h: Math.abs(p[1][1] - p[0][1]),
  };
}
function toStrip(S) {
  const p = [
    [S.x, S.y],
    [S.x + S.w, S.y + S.h],
  ].map(([x, y]) => {
    const [u, v] = rot((x - G.cx) / G.k, (y - G.cy) / G.k, -G.r);
    return [G.vx + u, G.vy + v];
  });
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
    t = 10 * G.dpr;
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
    mn = 24 * G.dpr;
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
