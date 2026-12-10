// SPDX-License-Identifier: GPL-2.0-or-later
struct U { W: u32, rows: u32, top: u32, H: u32, liftTop: u32, inTop: u32, out0: u32, outRows: u32, r: u32, opencvEllipseBits: u32 }
@group(0) @binding(0) var<uniform> u: U;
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
}
