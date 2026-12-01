// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const DUST_MODEL = "dust.bin";

const DUST_MIN_MEAN_DENSITY = 0.03,
  DUST_MIN_SPOT_PIXELS = 6,
  DUST_DENSITY_PER_INPUT_UNIT = 0.3,
  DUST_DENSITY_PER_OUTPUT_UNIT = 0.1;
const DUST_SPOT_WALK_RADIUS = 5;
const DUST_PREP_MEDIAN_FIRST_WORD = 5;
const DUST_UNET_LEVELS = 5;
const SPARE_SAMPLES_FOR_A_BAND_WRITE_IN_WHOLE_U32S = 2;
const WEBGPU_DEFAULT_MIN_UNIFORM_BUFFER_OFFSET_ALIGNMENT = 256;
const DUST_UNIFORM_SLOT_BYTES = WEBGPU_DEFAULT_MIN_UNIFORM_BUFFER_OFFSET_ALIGNMENT,
  DUST_SLOTS_PER_STAGE = 32;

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
const DUST_WGSL_SAMPLE = `
fn sample(i: u32) -> f32 { return f32((band[i >> 1u] >> ((i & 1u) * 16u)) & 0xffffu); }`;
const DUST_WGSL = {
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
  dst[i] = (density(sample(s)) - u.m0) / ${DUST_DENSITY_PER_INPUT_UNIT};
  dst[n + i] = (density(sample(s + 1u)) - u.m1) / ${DUST_DENSITY_PER_INPUT_UNIT};
  dst[2u * n + i] = (density(sample(s + 2u)) - u.m2) / ${DUST_DENSITY_PER_INPUT_UNIT};
  dst[6u * n + i] = u.sc;
}`,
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
fn fetchAUpsampledBilinearAlignCornersFalse(c: u32, x: u32, y: u32) -> f32 {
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
        if (c < u.ca) { v = fetchAUpsampledBilinearAlignCornersFalse(c, u32(gx), u32(gy)); } else { v = b[(c - u.ca) * n + u32(gy) * u.w + u32(gx)]; }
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
  let softplusBeta1Threshold20 = select(log(1.0 + exp(o)), o, o > vec3f(20.0));
  let d = softplusBeta1Threshold20 * ${DUST_DENSITY_PER_OUTPUT_UNIT};
  lift[(u.row + g.y) * u.W + u.fx + g.x] = vec2u(pack2x16float(d.xy), pack2x16float(vec2f(d.z, 0.0)));
}`,
};
const DUST_WGSL_POST = `
struct U { W: u32, rows: u32, top: u32, H: u32, liftTop: u32, inTop: u32, out0: u32, outRows: u32, r: u32, opencvEllipseBits: u32 }
@group(0) @binding(0) var<uniform> u: U;`;
Object.assign(DUST_WGSL, {
  accept: `${DUST_WGSL_POST}
@group(0) @binding(1) var<storage, read> lift: array<vec2u>;
@group(0) @binding(2) var<storage, read_write> m: array<f32>;
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.W || g.y >= u.rows) { return; }
  let l = lift[(u.top + g.y - u.liftTop) * u.W + g.x];
  let a = unpack2x16float(l.x);
  let b = unpack2x16float(l.y);
  m[g.y * u.W + g.x] = select(0.0, 1.0, (a.x + a.y + b.x) / 3.0 >= ${DUST_MIN_MEAN_DENSITY});
}`,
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
  var qx = array<i32, ${DUST_MIN_SPOT_PIXELS}>();
  var qy = array<i32, ${DUST_MIN_SPOT_PIXELS}>();
  seen[1] = 1u << 28u;
  var head = 0;
  var tail = 1;
  var count = 1;
  loop {
    if (count >= ${DUST_MIN_SPOT_PIXELS} || head >= tail) { break; }
    let cx = qx[head];
    let cy = qy[head];
    head++;
    for (var dy = -1; dy <= 1; dy++) {
      for (var dx = -1; dx <= 1; dx++) {
        let nx = cx + dx;
        let ny = cy + dy;
        if ((dx == 0 && dy == 0) || abs(nx) > ${DUST_SPOT_WALK_RADIUS} || abs(ny) > ${DUST_SPOT_WALK_RADIUS} || count >= ${DUST_MIN_SPOT_PIXELS}) { continue; }
        let bit = u32((ny + ${DUST_SPOT_WALK_RADIUS}) * ${2 * DUST_SPOT_WALK_RADIUS + 1} + nx + ${DUST_SPOT_WALK_RADIUS});
        if ((seen[bit >> 5u] & (1u << (bit & 31u))) != 0u) { continue; }
        if (!on(i32(g.x) + nx, i32(g.y) + ny)) { continue; }
        seen[bit >> 5u] |= 1u << (bit & 31u);
        if (tail < ${DUST_MIN_SPOT_PIXELS}) { qx[tail] = nx; qy[tail] = ny; tail++; }
        count++;
      }
    }
  }
  o[i] = select(0.0, 1.0, count >= ${DUST_MIN_SPOT_PIXELS});
}`,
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
      if ((u.opencvEllipseBits & (1u << bit)) != 0u && x >= 0 && y >= 0 && x < i32(u.W) && y < i32(u.rows)) {
        v = max(v, m[u32(y) * u.W + u32(x)]);
      }
    }
  }
  o[g.y * u.W + g.x] = v;
}`,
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

const DUST_CPU_ADAPTER_NAMES = /swiftshader|llvmpipe|lavapipe|softpipe|software|basic render/i,
  DUST_CHROMIUM_LINUX_GPU_FLAGS = " (Chromium on Linux: --enable-unsafe-webgpu --enable-features=Vulkan " +
    "--use-angle=gl-egl; chrome://gpu says what WebGPU runs on)";
let dustNetPromiseOrNull = null,
  dustGpuAdapterName = "";
function dustReady() {
  if (!dustNetPromiseOrNull)
    dustNetPromiseOrNull = dustOpen().catch((e) => {
      dustNetPromiseOrNull = null;
      throw e;
    });
  return dustNetPromiseOrNull;
}
async function dustOpen() {
  if (new Uint8Array(new Uint16Array([1]).buffer)[0] !== 1)
    throw new Error("dust removal reads 16-bit samples little-endian: this machine is not");
  if (!navigator.gpu)
    throw new Error("this browser has no WebGPU (the GPU access dust removal runs on): use Chrome or Edge");
  const adapter = await navigator.gpu.requestAdapter({ powerPreference: "high-performance" });
  if (!adapter) throw new Error("WebGPU found no GPU to run dust removal on" + DUST_CHROMIUM_LINUX_GPU_FLAGS);
  const info = adapter.info || {},
    gpu = [info.vendor, info.architecture, info.device, info.description]
      .filter(Boolean).join(" ") || "an adapter without a name";
  if (info.isFallbackAdapter || adapter.isFallbackAdapter || DUST_CPU_ADAPTER_NAMES.test(gpu))
    throw new Error("WebGPU runs on the CPU here (" + gpu + "), not on the graphics card: " +
                    "dust removal needs the GPU" + DUST_CHROMIUM_LINUX_GPU_FLAGS);
  dustGpuAdapterName = gpu;
  const device = await adapter.requestDevice();
  device.lost.then(() => {
    dustNetPromiseOrNull = null;
  });
  const r = await fetch(DUST_MODEL);
  if (!r.ok) throw new Error(DUST_MODEL + " (the dust network): " + r.status + " " + r.statusText);
  const net = await ft("dustModel", new Uint8Array(await r.arrayBuffer()));
  const weights = device.createBuffer({ size: net.data.byteLength,
                                        usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST });
  device.queue.writeBuffer(weights, 0, net.data);
  const kern = net.kernels;
  const kernels = device.createBuffer({ size: Math.ceil(kern.length / 4) * 16,
                                        usage: GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST });
  device.queue.writeBuffer(kernels, 0, new Float32Array(kern));
  const pipes = {};
  await Promise.all(Object.entries(DUST_WGSL).map(async ([name, code]) => {
    const module = device.createShaderModule({ code: DUST_WGSL_COMMON + code });
    pipes[name] = await device.createComputePipelineAsync({ layout: "auto", compute: { module, entryPoint: "main" } });
  }));
  return { device, gpu, pipes, weights, at: net.at, kernels, k0: net.k0, widths: net.widths,
           shapes: net.shapes, ellipse: net.ellipse };
}


async function dustCleaner(columns, rows, ppi) {
  const checkFrameBeforeGpuOpens = () => ft("dustPlan", columns, rows, ppi);
  await checkFrameBeforeGpuOpens();
  const net = await dustReady();
  return dustMake(net, columns, rows, await ft("dustPlan", columns, rows, ppi, net.widths));
}
function dustMake(net, W, H, plan) {
  const dev = net.device,
    P = net.pipes,
    U = GPUBufferUsage,
    made = [],
    rowSamples = W * 3,
    B = plan.buffers;
  const buffer = (size, usage) => {
    const b = dev.createBuffer({ size, usage: usage || U.STORAGE });
    made.push(b);
    return b;
  };
  const x0 = buffer(B.input),
    blurTmp = buffer(B.blur),
    firstConvOut = [],
    blockOut = [],
    pooledIn = [];
  for (let k = 0; k < DUST_UNET_LEVELS; k++) {
    firstConvOut.push(buffer(B.conv[k]));
    blockOut.push(buffer(B.block[k]));
    pooledIn.push(k ? buffer(B.pool[k - 1]) : null);
  }
  const band = buffer(B.band, U.STORAGE | U.COPY_DST),
    lifts = [buffer(B.lift, U.STORAGE | U.COPY_SRC | U.COPY_DST),
             buffer(B.lift, U.STORAGE | U.COPY_SRC | U.COPY_DST)];
  const plane = () => buffer(B.plane),
    [A, Bp, C, D, E] = [plane(), plane(), plane(), plane(), plane()],
    CH = buffer(B.planes3),
    T3 = buffer(B.planes3),
    CS = buffer(B.planes3),
    out = buffer(B.out, U.STORAGE | U.COPY_SRC),
    read = buffer(B.out, U.MAP_READ | U.COPY_DST);
  const uni = buffer(2 * DUST_SLOTS_PER_STAGE * DUST_UNIFORM_SLOT_BYTES, U.UNIFORM | U.COPY_DST),
    ub = new ArrayBuffer(2 * DUST_SLOTS_PER_STAGE * DUST_UNIFORM_SLOT_BYTES),
    uv = new DataView(ub);
  let slotNext = 0;
  const bind = (pipe, ...res) => {
    const slot = slotNext++;
    const entries = [{ binding: 0, resource: { buffer: uni, offset: slot * DUST_UNIFORM_SLOT_BYTES, size: 64 } }];
    res.forEach((b, i) => entries.push({ binding: i + 1, resource: { buffer: b } }));
    return { slot, pipe: P[pipe], group: dev.createBindGroup({ layout: P[pipe].getBindGroupLayout(0), entries }) };
  };
  const put = (d, words) => words.forEach((v, i) => uv.setUint32(d.slot * DUST_UNIFORM_SLOT_BYTES + 4 * i, v, true));
  const run = (pass, d, groups) => {
    pass.setPipeline(d.pipe);
    pass.setBindGroup(0, d.group);
    pass.dispatchWorkgroups(...groups);
  };

  const dispatchesBySlot = {
    prep: bind("prep", band, x0),
    blurX: bind("blur", x0, blurTmp, net.kernels),
    blurY: bind("blur", blurTmp, x0, net.kernels),
    head0: bind("head", blockOut[0], net.weights, lifts[0]),
    head1: bind("head", blockOut[0], net.weights, lifts[1]),
  };
  let j = 0;
  for (let k = 0; k < DUST_UNET_LEVELS; k++) {
    if (k) dispatchesBySlot["pool" + k] = bind("pool", blockOut[k - 1], pooledIn[k]);
    dispatchesBySlot["conv" + j++] = bind("conv", k ? pooledIn[k] : x0, x0, net.weights, firstConvOut[k]);
    dispatchesBySlot["conv" + j++] = bind("conv", firstConvOut[k], x0, net.weights, blockOut[k]);
  }
  for (let k = DUST_UNET_LEVELS - 2; k >= 0; k--) {
    dispatchesBySlot["conv" + j++] = bind("conv", blockOut[k + 1], blockOut[k], net.weights, firstConvOut[k]);
    dispatchesBySlot["conv" + j++] = bind("conv", firstConvOut[k], x0, net.weights, blockOut[k]);
  }
  if (slotNext > DUST_SLOTS_PER_STAGE) throw new Error("dust removal: " + slotNext + " network slots");
  slotNext = DUST_SLOTS_PER_STAGE;
  Object.assign(dispatchesBySlot, {
    accept0: bind("accept", lifts[0], A),
    accept1: bind("accept", lifts[1], A),
    spots: bind("spots", A, Bp),
    grow: bind("dilate", Bp, C),
    edgeGrow: bind("dilate", C, A),
    edgeX: bind("blur", A, D, net.kernels),
    edgeY: bind("blur", D, A, net.kernels),
    weightGrow: bind("dilate", C, Bp),
    weightX: bind("blur", Bp, D, net.kernels),
    weightY: bind("blur", D, Bp, net.kernels),
    lifted0: bind("lifted", lifts[0], band, A, C, E, CH),
    lifted1: bind("lifted", lifts[1], band, A, C, E, CH),
    colourX: bind("blur", CH, T3, net.kernels),
    colourY: bind("blur", T3, CS, net.kernels),
    out: bind("out", band, A, C, Bp, E, CH, CS, out),
  });
  if (slotNext > 2 * DUST_SLOTS_PER_STAGE) throw new Error("dust removal: " + slotNext + " slots");

  let heldSamples = new Uint16Array(SPARE_SAMPLES_FOR_A_BAND_WRITE_IN_WHOLE_U32S),
    heldTopRow = 0,
    heldRowCount = 0,
    got = 0,
    next = 0,
    dead = false;
  const hist = new Uint32Array(65536),
    density = (v) => Math.fround(-Math.log10(Math.max(Math.fround(v / 65535), 1e-5)));
  function medianDensityFromSampleHistogram(c, y0, y1, xa, xb) {
    hist.fill(0);
    for (let y = y0; y < y1; y++)
      for (let i = ((y - heldTopRow) * W + xa) * 3 + c, e = i + (xb - xa) * 3; i < e; i += 3) hist[heldSamples[i]]++;
    const n = (y1 - y0) * (xb - xa),
      lowerMiddleRank = (n - 1) >> 1,
      upperMiddleRank = n >> 1;
    let seen = 0,
      a = -1,
      b = -1;
    for (let v = 0; v < 65536 && b < 0; v++) {
      seen += hist[v];
      if (a < 0 && seen > lowerMiddleRank) a = v;
      if (seen > upperMiddleRank) b = v;
    }
    return Math.fround((density(a) + density(b)) / 2);
  }
  function hold(v) {
    const need = heldRowCount * rowSamples + v.length + SPARE_SAMPLES_FOR_A_BAND_WRITE_IN_WHOLE_U32S;
    if (need > heldSamples.length) {
      const grown = new Uint16Array(Math.max(need, heldSamples.length * 2));
      grown.set(heldSamples.subarray(0, heldRowCount * rowSamples));
      heldSamples = grown;
    }
    heldSamples.set(v, heldRowCount * rowSamples);
    heldRowCount += v.length / rowSamples;
  }
  function drop(top) {
    if (top <= heldTopRow) return;
    const k = top - heldTopRow;
    heldSamples.copyWithin(0, k * rowSamples, heldRowCount * rowSamples);
    heldRowCount -= k;
    heldTopRow = top;
  }

  async function tileRow(row) {
    dev.queue.writeBuffer(band, 0, heldSamples, (row.top - heldTopRow) * rowSamples, row.samples);
    if (row.carry) {
      const e = dev.createCommandEncoder();
      e.copyBufferToBuffer(lifts[1 - row.lift], row.carry[0], lifts[row.lift], 0, row.carry[1]);
      dev.queue.submit([e.finish()]);
    }
    for (const t of row.tiles) tile(t);
    const done = [];
    for (const sub of row.subs) done.push(await repair(sub));
    return done;
  }
  function tile(t) {
    const [y0, y1, x0, x1] = t.median,
      prep = dispatchesBySlot[t.dispatches[0].slot];
    for (const d of t.dispatches) put(dispatchesBySlot[d.slot], d.words);
    for (let c = 0; c < 3; c++)
      uv.setFloat32(prep.slot * DUST_UNIFORM_SLOT_BYTES + 4 * (DUST_PREP_MEDIAN_FIRST_WORD + c), medianDensityFromSampleHistogram(c, y0, y1, x0, x1), true);
    dev.queue.writeBuffer(uni, 0, ub, 0, DUST_SLOTS_PER_STAGE * DUST_UNIFORM_SLOT_BYTES);
    const e = dev.createCommandEncoder(),
      pass = e.beginComputePass();
    for (const d of t.dispatches) run(pass, dispatchesBySlot[d.slot], d.groups);
    pass.end();
    dev.queue.submit([e.finish()]);
  }
  async function repair(sub) {
    for (const d of sub.dispatches) put(dispatchesBySlot[d.slot], d.words);
    dev.queue.writeBuffer(uni, DUST_SLOTS_PER_STAGE * DUST_UNIFORM_SLOT_BYTES, ub, DUST_SLOTS_PER_STAGE * DUST_UNIFORM_SLOT_BYTES, DUST_SLOTS_PER_STAGE * DUST_UNIFORM_SLOT_BYTES);
    const e = dev.createCommandEncoder(),
      pass = e.beginComputePass();
    for (const d of sub.dispatches) run(pass, dispatchesBySlot[d.slot], d.groups);
    pass.end();
    e.copyBufferToBuffer(out, 0, read, 0, sub.read);
    dev.queue.submit([e.finish()]);
    await read.mapAsync(GPUMapMode.READ, 0, sub.read);
    const bytes = new Uint8Array(read.getMappedRange(0, sub.read)).slice(0, sub.bytes);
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
    async pushCopyOf(bytes) {
      if (dead) throw new Error("dust removal: this frame's cleaner is closed");
      if (bytes.length % (rowSamples * 2)) throw new Error("dust removal: not whole rows");
      const v = bytes.byteOffset % 2 ? new Uint16Array(bytes.slice().buffer)
                                     : new Uint16Array(bytes.buffer, bytes.byteOffset, bytes.length / 2);
      got += v.length / rowSamples;
      if (got > H) throw new Error("dust removal: more than the frame's " + H + " rows");
      hold(v);
      const done = [];
      while (next < plan.rows.length && got >= plan.rows[next].ready) {
        const row = plan.rows[next];
        done.push(...(await tileRow(row)));
        next++;
        drop(row.keep);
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
