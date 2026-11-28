// SPDX-License-Identifier: GPL-2.0-or-later
// Dust taken off a frame on the GPU (WebGPU), before its print.
//
// The dust network (dust.bin: a U-Net trained on dusty 6300 ppi colour
// negative scans and the same frames cleaned by hand, and on those pairs
// sampled as the scanner samples every resolution the page offers and
// the preview) predicts, per pixel and colour, the density dust adds.
// Its input says the resolution (a 7th plane); a resolution it was not
// measured at (DUST_PPIS) is refused. Where it predicts at least DUST_KEEP
// on average (spots of DUST_SPOT pixels or more), that density comes off:
// the picture under the dust stays, nothing is painted over. The repair
// has a soft edge, and the colour inside it is smoothed (dust is grey:
// the colour fringes at its edges go). On frames the network never saw,
// at every resolution: 74-80 % of the dust's density off at 6300 ppi,
// 44-82 % from 1220 to 4800, the preview's visible fibres gone; the
// picture away from dust changed on 0.1-0.3 % of its pixels.
//
// A frame goes through as the re-apply reads its DNG (viewer.js), or a
// preview frame as the engine gives it (review.js): whole rows of 16-bit
// RGB (value / 65535 = transmittance), a band at a time.
// dustCleaner(columns, rows, ppi) takes them (push) and gives the cleaned
// rows in the same layout, up to DUST_TILE + DUST_MARGIN + DUST_REACH rows
// behind; end() checks every row came. Pixels the repair does not reach
// come back bit for bit. The network runs on tiles of DUST_TILE pixels
// with DUST_MARGIN pixels of context, as it was measured: its input is
// each colour's density less the tile's median (over DUST_IN_SCALE),
// beside a blurred copy. The repair then runs in sub-bands of DUST_SUB
// rows. Without WebGPU on a graphics card (navigator.gpu, an adapter
// that is not a CPU) dustCleaner throws: there is no other way to take
// the dust off. index.html loads this deferred, before
// viewer.js.
//
// dust.bin (306 KB) sits beside this file in git (.forgejo/hygiene.sh
// lets our own models through) and deploys with the page. DUST_SHA256
// pins the one measured: another file is refused, never run.
"use strict";

const DUST_MODEL = "dust.bin",
  DUST_SHA256 = "da6f2597ce037fc298a0faf2876ff5664321f0ae20d001c6294c30bb57e2b7df";

// a tile's own pixels, and the context around it (each side)
const DUST_TILE = 512,
  DUST_MARGIN = 48,
  // rows past a row the repair reads: spots (5) + grow (2) + the colour
  // blur's reach (16) + the gate's (1 + 6), rounded up
  DUST_REACH = 32,
  // rows the repair writes per sub-band
  DUST_SUB = 128,
  // density (D) the network's mean over the colours must reach
  DUST_KEEP = 0.03,
  // a spot smaller than this (pixels, 8-connected) is grain
  DUST_SPOT = 6,
  // density per network input unit, density per output unit (softplus)
  DUST_IN_SCALE = 0.3,
  DUST_OUT_UNIT = 0.1,
  // the input's blurred copy, the gate's soft edge, the colour weight's
  // edge, the colour smoothing (sigmas, pixels)
  DUST_SIGMA_INPUT = 4,
  DUST_SIGMA_GATE = 1.5,
  DUST_SIGMA_WEIGHT = 1,
  DUST_SIGMA_COLOUR = 4,
  // the smallest frame side the network's 4 halvings take
  DUST_MIN_SIDE = 64,
  // the resolutions it was measured at: the preview (525) and index.html's
  // PPI; the scale plane is log2(6300 / ppi) / 4
  DUST_PPIS = [525, 1220, 1730, 2450, 3000, 3460, 4000, 4800, 6300];
// a tile with its context, pixels per side
const DUST_SPAN = DUST_TILE + 2 * DUST_MARGIN;
// the input planes: each colour's density, its blurred copy, the scale
const DUST_PLANES = 7,
  // the network's levels (4 halvings)
  DUST_LEVELS = 5;
// the convs of a network of these channels per level, as dust.bin holds
// them: [out, in, kernel]; down 0..4, up 3..0, the last 1x1
function dustShapes(widths) {
  const c = [];
  for (let k = 0; k < DUST_LEVELS; k++)
    c.push([widths[k], k ? widths[k - 1] : DUST_PLANES, 3], [widths[k], widths[k], 3]);
  for (let k = DUST_LEVELS - 2; k >= 0; k--)
    c.push([widths[k], widths[k + 1] + widths[k], 3], [widths[k], widths[k], 3]);
  c.push([3, widths[0], 1]);
  return c;
}
// one uniform slot per dispatch (minUniformBufferOffsetAlignment); the
// network's slots first, the repair's from DUST_SLOTS
const DUST_SLOT = 256,
  DUST_SLOTS = 32;

// dust.bin: "FTDM", u32 version 2, u32 count, then per conv u32 out, in,
// kernel, a float32 scale per output, its weights [out][in][ky][kx] as
// int8 (weight = int8 x its output's scale; BatchNorm folded in), its
// float32 biases -> {widths, convs: [{out, in, k, w, b}]} (Float32Array).
// The widths come from the convs (each a multiple of 16: the conv shader's
// outputs per thread), checked against the U-Net's shape
function dustParse(bytes) {
  const v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength),
    bad = (why) => new Error("dust.bin: " + why);
  if (bytes.length < 12 || String.fromCharCode(...bytes.subarray(0, 4)) !== "FTDM")
    throw bad("not a dust network");
  if (v.getUint32(4, true) !== 2) throw bad("version " + v.getUint32(4, true) + ", this page reads 2");
  const count = v.getUint32(8, true),
    convs = [];
  let at = 12;
  for (let n = 0; n < count; n++) {
    if (at + 12 > bytes.length) throw bad("ends early");
    const [o, i, k] = [0, 4, 8].map((d) => v.getUint32(at + d, true));
    at += 12;
    const w = new Float32Array(o * i * k * k),
      b = new Float32Array(o),
      per = i * k * k;
    if (at + 8 * o + w.length > bytes.length) throw bad("ends early");
    const scale = [];
    for (let j = 0; j < o; j++, at += 4) scale.push(v.getFloat32(at, true));
    for (let j = 0; j < w.length; j++, at++) w[j] = v.getInt8(at) * scale[Math.floor(j / per)];
    for (let j = 0; j < o; j++, at += 4) b[j] = v.getFloat32(at, true);
    convs.push({ out: o, in: i, k, w, b });
  }
  if (at !== bytes.length) throw bad((bytes.length - at) + " bytes past its last conv");
  const widths = [];
  for (let k = 0; k < DUST_LEVELS; k++) widths.push(convs[2 * k] ? convs[2 * k].out : 0);
  const shapes = dustShapes(widths);
  if (count !== shapes.length) throw bad(count + " convs, a U-Net of " + DUST_LEVELS + " levels has " + shapes.length);
  convs.forEach((c, n) => {
    const [o, i, k] = shapes[n];
    if (c.out !== o || c.in !== i || c.k !== k)
      throw bad("conv " + n + " is " + [c.out, c.in, c.k].join("x") + ", not " + [o, i, k].join("x"));
  });
  if (widths.some((x) => x % 16)) throw bad("channels " + widths.join(" ") + ": each a multiple of 16");
  return { widths, convs };
}
// the weights as the shaders read them, one Float32Array: each 3x3 conv
// [in][ky*3+kx][out] then its biases, each at a multiple of 4 floats;
// the last (1x1) conv [out][in] then its 3 biases -> {data, at: [{w, b}]}
// (float offsets)
function dustPack(convs) {
  const at = [];
  let n = 0;
  const take = (k) => {
    const o = n;
    n += Math.ceil(k / 4) * 4;
    return o;
  };
  for (const c of convs) at.push({ w: take(c.w.length), b: take(c.b.length) });
  const data = new Float32Array(n);
  convs.forEach((c, j) => {
    const { w, b } = at[j];
    if (c.k === 3)
      for (let o = 0; o < c.out; o++)
        for (let i = 0; i < c.in; i++)
          for (let q = 0; q < 9; q++) data[w + (i * 9 + q) * c.out + o] = c.w[(o * c.in + i) * 9 + q];
    else data.set(c.w, w);
    data.set(c.b, b);
  });
  return { data, at };
}
// a Gaussian kernel as OpenCV makes it for a float image (ksize
// round(8 sigma + 1) | 1, normalised): its taps
function dustGauss(sigma) {
  const r = (Math.round(sigma * 8 + 1) | 1) >> 1,
    k = [];
  for (let i = -r; i <= r; i++) k.push(Math.exp((-i * i) / (2 * sigma * sigma)));
  const s = k.reduce((a, b) => a + b, 0);
  return k.map((x) => x / s);
}
// OpenCV's MORPH_ELLIPSE of (2r+1) x (2r+1) as bits, row by row
function dustEllipse(r) {
  let bits = 0;
  for (let y = 0; y <= 2 * r; y++) {
    const dy = y - r,
      dx = Math.round(r * Math.sqrt((r * r - dy * dy) / (r * r)));
    for (let x = Math.max(r - dx, 0); x < Math.min(r + dx + 1, 2 * r + 1); x++) bits |= 1 << (y * (2 * r + 1) + x);
  }
  return bits;
}

const DUST_WGSL_COMMON = `
const LOG2_10 = 3.32192809488736235;
const LOG10_2 = 0.30102999566398120;
fn reflect101(i: i32, n: i32) -> i32 {
  if (n <= 1) { return 0; }
  var j = i;
  loop {
    if (j < 0) { j = -j; } else if (j >= n) { j = 2 * n - 2 - j; } else { break; }
  }
  return j;
}`;
// the samples of a band of rows (16-bit, two to a u32)
const DUST_WGSL_SAMPLE = `
fn sample(i: u32) -> f32 { return f32((band[i >> 1u] >> ((i & 1u) * 16u)) & 0xffffu); }`;
const DUST_WGSL = {
  // a tile's input: each colour's density less the tile's median; its
  // last plane the scale (the blur fills planes 3..5)
  prep: `
struct U { W: u32, x0: u32, y0: u32, tw: u32, th: u32, m0: f32, m1: f32, m2: f32, sc: f32 }
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> band: array<u32>;
@group(0) @binding(2) var<storage, read_write> dst: array<f32>;
${DUST_WGSL_SAMPLE}
fn density(t: f32) -> f32 { return -log2(max(t / 65535.0, 1e-5)) * LOG10_2; }
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.tw || g.y >= u.th) { return; }
  let s = ((u.y0 + g.y) * u.W + u.x0 + g.x) * 3u;
  let n = u.tw * u.th;
  let i = g.y * u.tw + g.x;
  dst[i] = (density(sample(s)) - u.m0) / ${DUST_IN_SCALE};
  dst[n + i] = (density(sample(s + 1u)) - u.m1) / ${DUST_IN_SCALE};
  dst[2u * n + i] = (density(sample(s + 2u)) - u.m2) / ${DUST_IN_SCALE};
  dst[6u * n + i] = u.sc;
}`,
  // a Gaussian along x or y over c planes: mirrored (OpenCV's
  // BORDER_REFLECT_101) at x's ends and at the frame's top and bottom
  // (rows: the buffer's rows from frame row top, frame h rows high); a
  // row past the buffer is clamped (its results are never used)
  blur: `
struct U { w: u32, rows: u32, c: u32, axis: u32, top: u32, h: u32, r: u32, k0: u32, soff: u32, doff: u32 }
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> src: array<f32>;
@group(0) @binding(2) var<storage, read_write> dst: array<f32>;
@group(0) @binding(3) var<storage, read> kern: array<f32>;
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.w || g.y >= u.rows) { return; }
  let n = u.w * u.rows;
  let r = i32(u.r);
  for (var c = 0u; c < u.c; c++) {
    var s = 0.0;
    for (var k = -r; k <= r; k++) {
      var at: u32;
      if (u.axis == 0u) {
        at = g.y * u.w + u32(reflect101(i32(g.x) + k, i32(u.w)));
      } else {
        let fr = reflect101(i32(u.top + g.y) + k, i32(u.h));
        at = u32(clamp(fr - i32(u.top), 0, i32(u.rows) - 1)) * u.w + g.x;
      }
      s += kern[u.k0 + u32(k + r)] * src[u.soff + c * n + at];
    }
    dst[u.doff + c * n + g.y * u.w + g.x] = s;
  }
}`,
  // a 3x3 conv (zero padding) + bias (+ ReLU), 16 outputs per thread;
  // the input is a (ca planes) then b (cb planes); a may be the level
  // below, then read bilinearly as PyTorch's interpolate (align_corners
  // false) to this size. Input tiles and weights go through workgroup
  // memory, CH input planes at a time
  conv: `
struct U { w: u32, h: u32, ca: u32, cb: u32, cout: u32, woff: u32, boff: u32, relu: u32, aw: u32, ah: u32, up: u32 }
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> a: array<f32>;
@group(0) @binding(2) var<storage, read> b: array<f32>;
@group(0) @binding(3) var<storage, read> wv: array<vec4f>;
@group(0) @binding(4) var<storage, read_write> o: array<f32>;
const CH = 8u;
var<workgroup> xs: array<f32, 2592>;
var<workgroup> ws: array<vec4f, 288>;
fn fetchA(c: u32, x: u32, y: u32) -> f32 {
  if (u.up == 0u) { return a[c * u.w * u.h + y * u.w + x]; }
  let sy = f32(u.ah) / f32(u.h);
  let sx = f32(u.aw) / f32(u.w);
  let fy = max(sy * (f32(y) + 0.5) - 0.5, 0.0);
  let fx = max(sx * (f32(x) + 0.5) - 0.5, 0.0);
  let y0 = u32(fy);
  let x0 = u32(fx);
  let y1 = min(y0 + 1u, u.ah - 1u);
  let x1 = min(x0 + 1u, u.aw - 1u);
  let ly = fy - f32(y0);
  let lx = fx - f32(x0);
  let p = c * u.aw * u.ah;
  return (1.0 - ly) * ((1.0 - lx) * a[p + y0 * u.aw + x0] + lx * a[p + y0 * u.aw + x1]) +
         ly * ((1.0 - lx) * a[p + y1 * u.aw + x0] + lx * a[p + y1 * u.aw + x1]);
}
@compute @workgroup_size(16, 16)
fn main(@builtin(local_invocation_id) l: vec3u, @builtin(workgroup_id) g: vec3u) {
  let x = g.x * 16u + l.x;
  let y = g.y * 16u + l.y;
  let co = g.z * 16u;
  let cin = u.ca + u.cb;
  let n = u.w * u.h;
  let li = l.y * 16u + l.x;
  let bq = (u.boff + co) / 4u;
  var s0 = wv[bq];
  var s1 = wv[bq + 1u];
  var s2 = wv[bq + 2u];
  var s3 = wv[bq + 3u];
  for (var c0 = 0u; c0 < cin; c0 += CH) {
    for (var i = li; i < CH * 324u; i += 256u) {
      let c = c0 + i / 324u;
      let r = i % 324u;
      let gx = i32(g.x * 16u + r % 18u) - 1;
      let gy = i32(g.y * 16u + r / 18u) - 1;
      var v = 0.0;
      if (c < cin && gx >= 0 && gy >= 0 && gx < i32(u.w) && gy < i32(u.h)) {
        if (c < u.ca) { v = fetchA(c, u32(gx), u32(gy)); } else { v = b[(c - u.ca) * n + u32(gy) * u.w + u32(gx)]; }
      }
      xs[i] = v;
    }
    for (var i = li; i < CH * 36u; i += 256u) {
      let c = c0 + i / 36u;
      var v = vec4f(0.0);
      if (c < cin) { v = wv[u.woff + ((c * 9u + (i % 36u) / 4u) * u.cout + co) / 4u + i % 4u]; }
      ws[i] = v;
    }
    workgroupBarrier();
    let m = min(CH, cin - c0);
    for (var c = 0u; c < m; c++) {
      for (var k = 0u; k < 9u; k++) {
        let v = xs[c * 324u + (l.y + k / 3u) * 18u + l.x + k % 3u];
        let q = (c * 9u + k) * 4u;
        s0 += v * ws[q];
        s1 += v * ws[q + 1u];
        s2 += v * ws[q + 2u];
        s3 += v * ws[q + 3u];
      }
    }
    workgroupBarrier();
  }
  if (x >= u.w || y >= u.h) { return; }
  if (u.relu != 0u) {
    s0 = max(s0, vec4f(0.0));
    s1 = max(s1, vec4f(0.0));
    s2 = max(s2, vec4f(0.0));
    s3 = max(s3, vec4f(0.0));
  }
  let p = co * n + y * u.w + x;
  o[p] = s0.x; o[p + n] = s0.y; o[p + 2u * n] = s0.z; o[p + 3u * n] = s0.w;
  o[p + 4u * n] = s1.x; o[p + 5u * n] = s1.y; o[p + 6u * n] = s1.z; o[p + 7u * n] = s1.w;
  o[p + 8u * n] = s2.x; o[p + 9u * n] = s2.y; o[p + 10u * n] = s2.z; o[p + 11u * n] = s2.w;
  o[p + 12u * n] = s3.x; o[p + 13u * n] = s3.y; o[p + 14u * n] = s3.z; o[p + 15u * n] = s3.w;
}`,
  // 2x2 max (the level below: the size halved, rounded down)
  pool: `
struct U { w: u32, h: u32, sw: u32, sh: u32 }
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> s: array<f32>;
@group(0) @binding(2) var<storage, read_write> d: array<f32>;
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.w || g.y >= u.h) { return; }
  let p = g.z * u.sw * u.sh + 2u * g.y * u.sw + 2u * g.x;
  d[g.z * u.w * u.h + g.y * u.w + g.x] = max(max(s[p], s[p + 1u]), max(s[p + u.sw], s[p + u.sw + 1u]));
}`,
  // the last 1x1 conv, softplus (PyTorch's: beta 1, threshold 20) x
  // DUST_OUT_UNIT: the dust's density per colour, the tile's own pixels
  // into the band's lift (float16, as it was measured)
  head: `
struct U { tw: u32, th: u32, cx: u32, cy: u32, cw: u32, ch: u32, W: u32, fx: u32, row: u32, hw: u32, hb: u32 }
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> s: array<f32>;
@group(0) @binding(2) var<storage, read> wf: array<f32>;
@group(0) @binding(3) var<storage, read_write> lift: array<vec2u>;
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.cw || g.y >= u.ch) { return; }
  let n = u.tw * u.th;
  let at = (u.cy + g.y) * u.tw + u.cx + g.x;
  var o = vec3f(wf[u.hb], wf[u.hb + 1u], wf[u.hb + 2u]);
  for (var i = 0u; i < 16u; i++) {
    o += s[i * n + at] * vec3f(wf[u.hw + i], wf[u.hw + 16u + i], wf[u.hw + 32u + i]);
  }
  let d = select(log(1.0 + exp(o)), o, o > vec3f(20.0)) * ${DUST_OUT_UNIT};
  lift[(u.row + g.y) * u.W + u.fx + g.x] = vec2u(pack2x16float(d.xy), pack2x16float(vec2f(d.z, 0.0)));
}`,
};
// the repair's shaders: one sub-band of rows (frame rows top .. top +
// rows), the whole width; the lift's rows from frame row liftTop, the
// input band's from inTop; r and elem: a grow's radius and ellipse
const DUST_WGSL_POST = `
struct U { W: u32, rows: u32, top: u32, H: u32, liftTop: u32, inTop: u32, out0: u32, outRows: u32, r: u32, elem: u32 }
@group(0) @binding(0) var<uniform> u: U;`;
Object.assign(DUST_WGSL, {
  // where the network's mean dust density reaches DUST_KEEP
  accept: `${DUST_WGSL_POST}
@group(0) @binding(1) var<storage, read> lift: array<vec2u>;
@group(0) @binding(2) var<storage, read_write> m: array<f32>;
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.W || g.y >= u.rows) { return; }
  let l = lift[(u.top + g.y - u.liftTop) * u.W + g.x];
  let a = unpack2x16float(l.x);
  let b = unpack2x16float(l.y);
  m[g.y * u.W + g.x] = select(0.0, 1.0, (a.x + a.y + b.x) / 3.0 >= ${DUST_KEEP});
}`,
  // a pixel kept when its 8-connected spot has DUST_SPOT pixels or more:
  // a walk from it, within 5 pixels (a smaller spot fits there whole; a
  // larger one shows DUST_SPOT pixels there)
  spots: `${DUST_WGSL_POST}
@group(0) @binding(1) var<storage, read> m: array<f32>;
@group(0) @binding(2) var<storage, read_write> o: array<f32>;
fn on(x: i32, y: i32) -> bool {
  if (x < 0 || y < 0 || x >= i32(u.W) || y >= i32(u.rows)) { return false; }
  return m[u32(y) * u.W + u32(x)] > 0.5;
}
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.W || g.y >= u.rows) { return; }
  let i = g.y * u.W + g.x;
  if (m[i] < 0.5) { o[i] = 0.0; return; }
  var seen = array<u32, 4>(0u, 0u, 0u, 0u);
  var qx = array<i32, ${DUST_SPOT}>();
  var qy = array<i32, ${DUST_SPOT}>();
  seen[1] = 1u << 28u;
  var head = 0;
  var tail = 1;
  var count = 1;
  loop {
    if (count >= ${DUST_SPOT} || head >= tail) { break; }
    let cx = qx[head];
    let cy = qy[head];
    head++;
    for (var dy = -1; dy <= 1; dy++) {
      for (var dx = -1; dx <= 1; dx++) {
        let nx = cx + dx;
        let ny = cy + dy;
        if ((dx == 0 && dy == 0) || abs(nx) > 5 || abs(ny) > 5 || count >= ${DUST_SPOT}) { continue; }
        let bit = u32((ny + 5) * 11 + nx + 5);
        if ((seen[bit >> 5u] & (1u << (bit & 31u))) != 0u) { continue; }
        if (!on(i32(g.x) + nx, i32(g.y) + ny)) { continue; }
        seen[bit >> 5u] |= 1u << (bit & 31u);
        if (tail < ${DUST_SPOT}) { qx[tail] = nx; qy[tail] = ny; tail++; }
        count++;
      }
    }
  }
  o[i] = select(0.0, 1.0, count >= ${DUST_SPOT});
}`,
  // grown by OpenCV's ellipse of radius r (elem: its bits); past the
  // frame (or the sub-band) is empty
  dilate: `${DUST_WGSL_POST}
@group(0) @binding(1) var<storage, read> m: array<f32>;
@group(0) @binding(2) var<storage, read_write> o: array<f32>;
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.W || g.y >= u.rows) { return; }
  let r = i32(u.r);
  var v = 0.0;
  for (var dy = -r; dy <= r; dy++) {
    for (var dx = -r; dx <= r; dx++) {
      let x = i32(g.x) + dx;
      let y = i32(g.y) + dy;
      let bit = u32((dy + r) * (2 * r + 1) + dx + r);
      if ((u.elem & (1u << bit)) != 0u && x >= 0 && y >= 0 && x < i32(u.W) && y < i32(u.rows)) {
        v = max(v, m[u32(y) * u.W + u32(x)]);
      }
    }
  }
  o[g.y * u.W + g.x] = v;
}`,
  // the dust's density off, through the gate (max(its soft edge, the
  // grown spots)), capped at full light; then each colour's density
  // split into the mean (lum) and the colour (ch, 3 planes)
  lifted: `${DUST_WGSL_POST}
@group(0) @binding(1) var<storage, read> lift: array<vec2u>;
@group(0) @binding(2) var<storage, read> band: array<u32>;
@group(0) @binding(3) var<storage, read> edge: array<f32>;
@group(0) @binding(4) var<storage, read> grown: array<f32>;
@group(0) @binding(5) var<storage, read_write> lum: array<f32>;
@group(0) @binding(6) var<storage, read_write> ch: array<f32>;
${DUST_WGSL_SAMPLE}
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.W || g.y >= u.rows) { return; }
  let fr = u.top + g.y;
  let i = g.y * u.W + g.x;
  let n = u.W * u.rows;
  let l = lift[(fr - u.liftTop) * u.W + g.x];
  let a = unpack2x16float(l.x);
  let b = unpack2x16float(l.y);
  let gate = max(edge[i], grown[i]);
  let s = ((fr - u.inTop) * u.W + g.x) * 3u;
  let t = vec3f(sample(s), sample(s + 1u), sample(s + 2u)) / 65535.0;
  let c = min(t * exp2(vec3f(a.x, a.y, b.x) * gate * LOG2_10), vec3f(1.0));
  let d = -log2(max(c, vec3f(1e-5))) * LOG10_2;
  let m = (d.x + d.y + d.z) / 3.0;
  lum[i] = m;
  ch[i] = d.x - m;
  ch[n + i] = d.y - m;
  ch[2u * n + i] = d.z - m;
}`,
  // the output rows (out0 .. out0 + outRows) as 16-bit, two to a u32:
  // the colour smoothed by its weight; a pixel neither the gate nor the
  // weight reaches is the input's sample, bit for bit
  out: `${DUST_WGSL_POST}
@group(0) @binding(1) var<storage, read> band: array<u32>;
@group(0) @binding(2) var<storage, read> edge: array<f32>;
@group(0) @binding(3) var<storage, read> grown: array<f32>;
@group(0) @binding(4) var<storage, read> weight: array<f32>;
@group(0) @binding(5) var<storage, read> lum: array<f32>;
@group(0) @binding(6) var<storage, read> ch: array<f32>;
@group(0) @binding(7) var<storage, read> chs: array<f32>;
@group(0) @binding(8) var<storage, read_write> o: array<u32>;
fn value(v: u32) -> u32 {
  let px = v / 3u;
  let c = v % 3u;
  let fr = u.out0 + px / u.W;
  let col = px % u.W;
  let j = ((fr - u.inTop) * u.W + col) * 3u + c;
  let t = (band[j >> 1u] >> ((j & 1u) * 16u)) & 0xffffu;
  let i = (fr - u.top) * u.W + col;
  let gate = max(edge[i], grown[i]);
  let w = weight[i];
  if (gate == 0.0 && w == 0.0) { return t; }
  let n = u.W * u.rows;
  let d = lum[i] + (1.0 - w) * ch[c * n + i] + w * chs[c * n + i];
  return u32(round(clamp(exp2(-d * LOG2_10), 0.0, 1.0) * 65535.0));
}
@compute @workgroup_size(256)
fn main(@builtin(global_invocation_id) g: vec3u) {
  let total = u.outRows * u.W * 3u;
  let k = g.x * 2u;
  if (k >= total) { return; }
  var hi = 0u;
  if (k + 1u < total) { hi = value(k + 1u); }
  o[g.x] = value(k) | (hi << 16u);
}`,
});

// a WebGPU adapter that is a CPU (its vendor, architecture, device or
// description); what Chromium on Linux needs for the graphics card
const DUST_CPU = /swiftshader|llvmpipe|lavapipe|softpipe|software|basic render/i,
  DUST_FLAGS = " (Chromium on Linux: --enable-unsafe-webgpu --enable-features=Vulkan " +
    "--use-angle=gl-egl; chrome://gpu says what WebGPU runs on)";
// the GPU, its pipelines and the network's weights: one per page (a
// promise; a lost device or a failure lets the next call try again).
// gpu: the adapter's name
let dustNet = null,
  dustGpu = "";
function dustReady() {
  if (!dustNet)
    dustNet = dustOpen().catch((e) => {
      dustNet = null;
      throw e;
    });
  return dustNet;
}
async function dustOpen() {
  if (new Uint8Array(new Uint16Array([1]).buffer)[0] !== 1)
    throw new Error("dust removal reads 16-bit samples little-endian: this machine is not");
  if (!navigator.gpu)
    throw new Error("this browser has no WebGPU (the GPU access dust removal runs on): use Chrome or Edge");
  const adapter = await navigator.gpu.requestAdapter({ powerPreference: "high-performance" });
  if (!adapter) throw new Error("WebGPU found no GPU to run dust removal on" + DUST_FLAGS);
  // a CPU behind WebGPU (SwiftShader, Mesa's llvmpipe): minutes a frame,
  // refused (no CPU path behind the GPU's)
  const info = adapter.info || {},
    gpu = [info.vendor, info.architecture, info.device, info.description]
      .filter(Boolean).join(" ") || "an adapter without a name";
  if (info.isFallbackAdapter || adapter.isFallbackAdapter || DUST_CPU.test(gpu))
    throw new Error("WebGPU runs on the CPU here (" + gpu + "), not on the graphics card: " +
                    "dust removal needs the GPU" + DUST_FLAGS);
  dustGpu = gpu;
  const device = await adapter.requestDevice();
  device.lost.then(() => {
    dustNet = null;
  });
  const r = await fetch(DUST_MODEL);
  if (!r.ok) throw new Error(DUST_MODEL + " (the dust network): " + r.status + " " + r.statusText);
  const bytes = new Uint8Array(await r.arrayBuffer()),
    sha = [...new Uint8Array(await crypto.subtle.digest("SHA-256", bytes))]
      .map((b) => b.toString(16).padStart(2, "0")).join("");
  if (sha !== DUST_SHA256)
    throw new Error(DUST_MODEL + " is not the dust network this page was measured with (SHA-256 " +
                    sha.slice(0, 12) + "..., wants " + DUST_SHA256.slice(0, 12) + "...)");
  const parsed = dustParse(bytes),
    net = dustPack(parsed.convs);
  const weights = device.createBuffer({ size: net.data.byteLength,
                                        usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST });
  device.queue.writeBuffer(weights, 0, net.data);
  // every kernel the blurs take, one after another
  const kern = [],
    k0 = {};
  for (const [name, sigma] of [["input", DUST_SIGMA_INPUT], ["gate", DUST_SIGMA_GATE],
                               ["weight", DUST_SIGMA_WEIGHT], ["colour", DUST_SIGMA_COLOUR]]) {
    const k = dustGauss(sigma);
    k0[name] = { at: kern.length, r: k.length >> 1 };
    kern.push(...k);
  }
  const kernels = device.createBuffer({ size: Math.ceil(kern.length / 4) * 16,
                                        usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST });
  device.queue.writeBuffer(kernels, 0, new Float32Array(kern));
  const pipes = {};
  await Promise.all(Object.entries(DUST_WGSL).map(async ([name, code]) => {
    const module = device.createShaderModule({ code: DUST_WGSL_COMMON + code });
    pipes[name] = await device.createComputePipelineAsync({ layout: "auto", compute: { module, entryPoint: "main" } });
  }));
  return { device, gpu, pipes, weights, at: net.at, kernels, k0, widths: parsed.widths,
           shapes: dustShapes(parsed.widths) };
}

// the cleaner of one frame (columns x rows at ppi): {push(bytes) -> the
// cleaned rows ready (bytes, maybe none), end() (every row came),
// free()}. push takes whole rows, in order; nothing is kept between frames
async function dustCleaner(columns, rows, ppi) {
  if (!(columns >= DUST_MIN_SIDE && rows >= DUST_MIN_SIDE))
    throw new Error("a frame of " + columns + " x " + rows + " pixels is too small for dust removal");
  if (!DUST_PPIS.includes(ppi))
    throw new Error("dust removal is not measured at " + ppi + " ppi (only " + DUST_PPIS.join(", ") + ")");
  return dustMake(await dustReady(), columns, rows, Math.log2(6300 / ppi) / 4);
}
function dustMake(net, W, H, scale) {
  const dev = net.device,
    P = net.pipes,
    U = GPUBufferUsage,
    made = [],
    rowSamples = W * 3;
  const buffer = (bytes, usage) => {
    const b = dev.createBuffer({ size: Math.max(16, Math.ceil(bytes / 16) * 16), usage: usage || U.STORAGE });
    made.push(b);
    return b;
  };
  // the network's planes for the largest tile; level k: its side, the
  // first conv's output (t), the block's (s), the pooled input (p)
  const S = DUST_SPAN,
    side = (k) => S >> k,
    x0 = buffer(DUST_PLANES * S * S * 4),
    blurTmp = buffer(3 * S * S * 4),
    t = [],
    s = [],
    p = [];
  const WS = net.widths;
  for (let k = 0; k < DUST_LEVELS; k++) {
    t.push(buffer(WS[k] * side(k) ** 2 * 4));
    s.push(buffer(WS[k] * side(k) ** 2 * 4));
    p.push(k ? buffer(WS[k - 1] * side(k) ** 2 * 4) : null);
  }
  // the band: the input rows the network and the repair read (packed
  // 16-bit); the lift of two bands (a band carries the last
  // 2 DUST_REACH rows of the one before)
  const bandMax = 2 * DUST_REACH + DUST_TILE + DUST_MARGIN,
    band = buffer(Math.ceil((bandMax * rowSamples) / 2) * 4, U.STORAGE | U.COPY_DST),
    liftRows = 2 * DUST_REACH + DUST_TILE,
    lifts = [buffer(liftRows * W * 8, U.STORAGE | U.COPY_SRC | U.COPY_DST),
             buffer(liftRows * W * 8, U.STORAGE | U.COPY_SRC | U.COPY_DST)];
  // the repair's planes over a sub-band with its reach
  const subMax = DUST_SUB + 2 * DUST_REACH,
    plane = () => buffer(subMax * W * 4),
    [A, B, C, D, E] = [plane(), plane(), plane(), plane(), plane()],
    CH = buffer(3 * subMax * W * 4),
    T3 = buffer(3 * subMax * W * 4),
    CS = buffer(3 * subMax * W * 4),
    outBytes = Math.ceil((DUST_SUB * rowSamples) / 2) * 4,
    out = buffer(outBytes, U.STORAGE | U.COPY_SRC),
    read = buffer(outBytes, U.MAP_READ | U.COPY_DST);
  // one uniform slot per dispatch
  const uni = buffer(2 * DUST_SLOTS * DUST_SLOT, U.UNIFORM | U.COPY_DST),
    ub = new ArrayBuffer(2 * DUST_SLOTS * DUST_SLOT),
    uv = new DataView(ub);
  let slotNext = 0;
  const bind = (pipe, ...res) => {
    const slot = slotNext++;
    const entries = [{ binding: 0, resource: { buffer: uni, offset: slot * DUST_SLOT, size: 64 } }];
    res.forEach((b, i) => entries.push({ binding: i + 1, resource: { buffer: b } }));
    return { slot, pipe: P[pipe], group: dev.createBindGroup({ layout: P[pipe].getBindGroupLayout(0), entries }) };
  };
  // the values of a slot: u32s (a float: {f: x})
  const put = (d, values) =>
    values.forEach((v, i) => {
      if (typeof v === "object") uv.setFloat32(d.slot * DUST_SLOT + 4 * i, v.f, true);
      else uv.setUint32(d.slot * DUST_SLOT + 4 * i, v, true);
    });
  const run = (pass, d, x, y, z) => {
    pass.setPipeline(d.pipe);
    pass.setBindGroup(0, d.group);
    pass.dispatchWorkgroups(x, y || 1, z || 1);
  };
  const g16 = (n) => Math.ceil(n / 16);

  // the network's dispatches (bound once: the buffers never move)
  const N = {
    prep: bind("prep", band, x0),
    blurX: bind("blur", x0, blurTmp, net.kernels),
    blurY: bind("blur", blurTmp, x0, net.kernels),
    heads: lifts.map((l) => bind("head", s[0], net.weights, l)),
    convs: [],
    pools: [null],
  };
  for (let k = 0; k < DUST_LEVELS; k++) {
    if (k) N.pools.push(bind("pool", s[k - 1], p[k]));
    N.convs.push(bind("conv", k ? p[k] : x0, x0, net.weights, t[k]), bind("conv", t[k], x0, net.weights, s[k]));
  }
  for (let k = DUST_LEVELS - 2; k >= 0; k--)
    N.convs.push(bind("conv", s[k + 1], s[k], net.weights, t[k]), bind("conv", t[k], x0, net.weights, s[k]));
  if (slotNext > DUST_SLOTS) throw new Error("dust removal: " + slotNext + " network slots");
  slotNext = DUST_SLOTS;
  // the repair's (lift: per band, either buffer)
  const R = {
    accept: lifts.map((l) => bind("accept", l, A)),
    spots: bind("spots", A, B),
    grow: bind("dilate", B, C),
    edgeGrow: bind("dilate", C, A),
    edgeX: bind("blur", A, D, net.kernels),
    edgeY: bind("blur", D, A, net.kernels),
    weightGrow: bind("dilate", C, B),
    weightX: bind("blur", B, D, net.kernels),
    weightY: bind("blur", D, B, net.kernels),
    lifted: lifts.map((l) => bind("lifted", l, band, A, C, E, CH)),
    colourX: bind("blur", CH, T3, net.kernels),
    colourY: bind("blur", T3, CS, net.kernels),
    out: bind("out", band, A, C, B, E, CH, CS, out),
  };
  if (slotNext > 2 * DUST_SLOTS) throw new Error("dust removal: " + slotNext + " slots");

  // the input rows held (frame rows stTop .. stTop + stRows; 2 samples
  // spare: a band's write rounds up to whole u32s); a tile's median per
  // colour from them (a histogram of the 16-bit samples)
  let st = new Uint16Array(2),
    stTop = 0,
    stRows = 0,
    got = 0,
    next = 0,
    liftTop = 0,
    lift = 0,
    dead = false;
  const hist = new Uint32Array(65536),
    density = (v) => Math.fround(-Math.log10(Math.max(Math.fround(v / 65535), 1e-5)));
  function median(c, y0, y1, xa, xb) {
    hist.fill(0);
    for (let y = y0; y < y1; y++)
      for (let i = ((y - stTop) * W + xa) * 3 + c, e = i + (xb - xa) * 3; i < e; i += 3) hist[st[i]]++;
    // densities fall as samples rise: the two middle ones (one when the
    // count is odd) are the same either way
    const n = (y1 - y0) * (xb - xa),
      lo = (n - 1) >> 1,
      hi = n >> 1;
    let seen = 0,
      a = -1,
      b = -1;
    for (let v = 0; v < 65536 && b < 0; v++) {
      seen += hist[v];
      if (a < 0 && seen > lo) a = v;
      if (seen > hi) b = v;
    }
    return Math.fround((density(a) + density(b)) / 2);
  }
  function hold(v) {
    const need = stRows * rowSamples + v.length + 2;
    if (need > st.length) {
      const grown = new Uint16Array(Math.max(need, st.length * 2));
      grown.set(st.subarray(0, stRows * rowSamples));
      st = grown;
    }
    st.set(v, stRows * rowSamples);
    stRows += v.length / rowSamples;
  }
  function drop(top) {
    if (top <= stTop) return;
    const k = top - stTop;
    st.copyWithin(0, k * rowSamples, stRows * rowSamples);
    stRows -= k;
    stTop = top;
  }

  // tile row r: its lift (the network on each tile), then the rows it
  // finishes, a sub-band at a time -> [bytes]
  async function tileRow(r) {
    const y0 = r * DUST_TILE,
      y1 = Math.min(H, y0 + DUST_TILE),
      top = Math.max(0, y0 - 2 * DUST_REACH),
      bottom = Math.min(H, y1 + DUST_MARGIN),
      was = lift,
      wasTop = liftTop,
      count = (bottom - top) * rowSamples;
    lift = r & 1;
    liftTop = top;
    dev.queue.writeBuffer(band, 0, st, (top - stTop) * rowSamples, count + (count & 1));
    if (y0 > top) {
      const e = dev.createCommandEncoder();
      e.copyBufferToBuffer(lifts[was], (top - wasTop) * W * 8, lifts[lift], 0, (y0 - top) * W * 8);
      dev.queue.submit([e.finish()]);
    }
    for (let x = 0; x < W; x += DUST_TILE) tile(y0, y1, top, x);
    const done = [],
      f0 = r ? y0 - DUST_REACH : 0,
      f1 = y1 === H ? H : y1 - DUST_REACH;
    for (let a = f0; a < f1; a += DUST_SUB) done.push(await repair(a, Math.min(f1, a + DUST_SUB), top));
    return done;
  }
  // one tile (its own pixels: rows y0 .. y1, columns x .. x + DUST_TILE;
  // the band's input from frame row top)
  function tile(y0, y1, top, x) {
    const ty0 = Math.max(0, y0 - DUST_MARGIN),
      ty1 = Math.min(H, y1 + DUST_MARGIN),
      tx0 = Math.max(0, x - DUST_MARGIN),
      tx1 = Math.min(W, x + DUST_TILE + DUST_MARGIN),
      tw = tx1 - tx0,
      th = ty1 - ty0,
      cw = Math.min(DUST_TILE, W - x),
      m = [0, 1, 2].map((c) => median(c, ty0, ty1, tx0, tx1)),
      ws = [tw],
      hs = [th],
      SH = net.shapes;
    for (let k = 1; k < DUST_LEVELS; k++) {
      ws.push(ws[k - 1] >> 1);
      hs.push(hs[k - 1] >> 1);
    }
    put(N.prep, [W, tx0, ty0 - top, tw, th, { f: m[0] }, { f: m[1] }, { f: m[2] }, { f: scale }]);
    const ki = net.k0.input;
    put(N.blurX, [tw, th, 3, 0, 0, th, ki.r, ki.at, 0, 0]);
    put(N.blurY, [tw, th, 3, 1, 0, th, ki.r, ki.at, 0, 3 * tw * th]);
    // the convs in dust.bin's order: down 0..4, then up 3..0 (the first
    // of each up block reads the level below, bilinearly, then the skip)
    let j = 0;
    for (let k = 0; k < DUST_LEVELS; k++) {
      if (k) put(N.pools[k], [ws[k], hs[k], ws[k - 1], hs[k - 1]]);
      for (let q = 0; q < 2; q++, j++)
        put(N.convs[j], [ws[k], hs[k], SH[j][1], 0, SH[j][0], net.at[j].w / 4, net.at[j].b, 1, 0, 0, 0]);
    }
    for (let k = DUST_LEVELS - 2; k >= 0; k--)
      for (let q = 0; q < 2; q++, j++)
        put(N.convs[j], q ? [ws[k], hs[k], SH[j][1], 0, SH[j][0], net.at[j].w / 4, net.at[j].b, 1, 0, 0, 0]
                          : [ws[k], hs[k], WS[k + 1], WS[k], SH[j][0], net.at[j].w / 4, net.at[j].b, 1,
                             ws[k + 1], hs[k + 1], 1]);
    put(N.heads[lift], [tw, th, x - tx0, y0 - ty0, cw, y1 - y0, W, x, y0 - liftTop, net.at[j].w, net.at[j].b]);
    dev.queue.writeBuffer(uni, 0, ub, 0, DUST_SLOTS * DUST_SLOT);
    const e = dev.createCommandEncoder(),
      pass = e.beginComputePass();
    run(pass, N.prep, g16(tw), g16(th));
    run(pass, N.blurX, g16(tw), g16(th));
    run(pass, N.blurY, g16(tw), g16(th));
    j = 0;
    for (let k = 0; k < DUST_LEVELS; k++) {
      if (k) run(pass, N.pools[k], g16(ws[k]), g16(hs[k]), WS[k - 1]);
      for (let q = 0; q < 2; q++, j++) run(pass, N.convs[j], g16(ws[k]), g16(hs[k]), WS[k] / 16);
    }
    for (let k = DUST_LEVELS - 2; k >= 0; k--)
      for (let q = 0; q < 2; q++, j++) run(pass, N.convs[j], g16(ws[k]), g16(hs[k]), WS[k] / 16);
    run(pass, N.heads[lift], g16(cw), g16(y1 - y0));
    pass.end();
    dev.queue.submit([e.finish()]);
  }
  // output rows a0 .. a1 (the band's input from frame row top) -> bytes
  async function repair(a0, a1, top) {
    const sTop = Math.max(0, a0 - DUST_REACH),
      rows = Math.min(H, a1 + DUST_REACH) - sTop,
      base = [W, rows, sTop, H, liftTop, top, a0, a1 - a0],
      blur = (k, c, axis) => [W, rows, c, axis, sTop, H, k.r, k.at, 0, 0],
      kg = net.k0.gate,
      kw = net.k0.weight,
      kc = net.k0.colour;
    put(R.accept[lift], base);
    put(R.spots, base);
    put(R.grow, [...base, 2, dustEllipse(2)]);
    put(R.edgeGrow, [...base, 1, dustEllipse(1)]);
    put(R.edgeX, blur(kg, 1, 0));
    put(R.edgeY, blur(kg, 1, 1));
    put(R.weightGrow, [...base, 2, dustEllipse(2)]);
    put(R.weightX, blur(kw, 1, 0));
    put(R.weightY, blur(kw, 1, 1));
    put(R.lifted[lift], base);
    put(R.colourX, blur(kc, 3, 0));
    put(R.colourY, blur(kc, 3, 1));
    put(R.out, base);
    dev.queue.writeBuffer(uni, DUST_SLOTS * DUST_SLOT, ub, DUST_SLOTS * DUST_SLOT, DUST_SLOTS * DUST_SLOT);
    const words = Math.ceil(((a1 - a0) * rowSamples) / 2),
      e = dev.createCommandEncoder(),
      pass = e.beginComputePass(),
      gx = g16(W),
      gy = g16(rows);
    for (const d of [R.accept[lift], R.spots, R.grow, R.edgeGrow, R.edgeX, R.edgeY, R.weightGrow, R.weightX,
                     R.weightY, R.lifted[lift], R.colourX, R.colourY])
      run(pass, d, gx, gy);
    run(pass, R.out, Math.ceil(words / 256));
    pass.end();
    e.copyBufferToBuffer(out, 0, read, 0, words * 4);
    dev.queue.submit([e.finish()]);
    await read.mapAsync(GPUMapMode.READ, 0, words * 4);
    const bytes = new Uint8Array(read.getMappedRange(0, words * 4)).slice(0, (a1 - a0) * rowSamples * 2);
    read.unmap();
    return bytes;
  }
  const join = (parts) => {
    const o = new Uint8Array(parts.reduce((n, x) => n + x.length, 0));
    let at = 0;
    for (const x of parts) {
      o.set(x, at);
      at += x.length;
    }
    return o;
  };
  return {
    async push(bytes) {
      if (dead) throw new Error("dust removal: this frame's cleaner is closed");
      if (bytes.length % (rowSamples * 2)) throw new Error("dust removal: not whole rows");
      const v = bytes.byteOffset % 2 ? new Uint16Array(bytes.slice().buffer)
                                     : new Uint16Array(bytes.buffer, bytes.byteOffset, bytes.length / 2);
      got += v.length / rowSamples;
      if (got > H) throw new Error("dust removal: more than the frame's " + H + " rows");
      hold(v);
      const done = [],
        tileRows = Math.ceil(H / DUST_TILE);
      while (next < tileRows && got >= Math.min(H, next * DUST_TILE + DUST_TILE + DUST_MARGIN)) {
        done.push(...(await tileRow(next)));
        next++;
        drop(Math.max(0, next * DUST_TILE - 2 * DUST_REACH));
      }
      return join(done);
    },
    end() {
      if (got !== H) throw new Error("dust removal: the frame ended at row " + got + " of " + H);
    },
    free() {
      dead = true;
      for (const b of made) b.destroy();
    },
  };
}
