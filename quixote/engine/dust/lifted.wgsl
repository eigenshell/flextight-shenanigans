// SPDX-License-Identifier: GPL-2.0-or-later
struct U { W: u32, rows: u32, top: u32, H: u32, liftTop: u32, inTop: u32, out0: u32, outRows: u32, r: u32, opencvEllipseBits: u32 }
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> lift: array<vec2u>;
@group(0) @binding(2) var<storage, read> band: array<u32>;
@group(0) @binding(3) var<storage, read> edge: array<f32>;
@group(0) @binding(4) var<storage, read> grown: array<f32>;
@group(0) @binding(5) var<storage, read_write> lum: array<f32>;
@group(0) @binding(6) var<storage, read_write> ch: array<f32>;

fn sample(i: u32) -> f32 { return f32((band[i >> 1u] >> ((i & 1u) * 16u)) & 0xffffu); }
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
}
