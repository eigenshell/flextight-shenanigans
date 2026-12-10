// SPDX-License-Identifier: GPL-2.0-or-later
struct U { W: u32, rows: u32, top: u32, H: u32, liftTop: u32, inTop: u32, out0: u32, outRows: u32, r: u32, opencvEllipseBits: u32 }
@group(0) @binding(0) var<uniform> u: U;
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
}
