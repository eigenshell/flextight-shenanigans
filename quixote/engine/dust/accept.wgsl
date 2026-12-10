// SPDX-License-Identifier: GPL-2.0-or-later
struct U { W: u32, rows: u32, top: u32, H: u32, liftTop: u32, inTop: u32, out0: u32, outRows: u32, r: u32, opencvEllipseBits: u32 }
@group(0) @binding(0) var<uniform> u: U;
const MIN_MEAN_DENSITY = 0.03;
@group(0) @binding(1) var<storage, read> lift: array<vec2u>;
@group(0) @binding(2) var<storage, read_write> m: array<f32>;
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.W || g.y >= u.rows) { return; }
  let l = lift[(u.top + g.y - u.liftTop) * u.W + g.x];
  let a = unpack2x16float(l.x);
  let b = unpack2x16float(l.y);
  m[g.y * u.W + g.x] = select(0.0, 1.0, (a.x + a.y + b.x) / 3.0 >= MIN_MEAN_DENSITY);
}
