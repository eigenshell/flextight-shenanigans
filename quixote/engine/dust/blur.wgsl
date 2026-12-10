// SPDX-License-Identifier: GPL-2.0-or-later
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
}
