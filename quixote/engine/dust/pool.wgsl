// SPDX-License-Identifier: GPL-2.0-or-later
struct U { w: u32, h: u32, sw: u32, sh: u32 }
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> s: array<f32>;
@group(0) @binding(2) var<storage, read_write> d: array<f32>;
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.w || g.y >= u.h) { return; }
  let p = g.z * u.sw * u.sh + 2u * g.y * u.sw + 2u * g.x;
  d[g.z * u.w * u.h + g.y * u.w + g.x] = max(max(s[p], s[p + 1u]), max(s[p + u.sw], s[p + u.sw + 1u]));
}
