// SPDX-License-Identifier: GPL-2.0-or-later
struct U { W: u32, x0: u32, y0: u32, tw: u32, th: u32, m0: f32, m1: f32, m2: f32, sc: f32 }
@group(0) @binding(0) var<uniform> u: U;
@group(0) @binding(1) var<storage, read> band: array<u32>;
@group(0) @binding(2) var<storage, read_write> dst: array<f32>;

fn sample(i: u32) -> f32 { return f32((band[i >> 1u] >> ((i & 1u) * 16u)) & 0xffffu); }
const DENSITY_PER_INPUT_UNIT = 0.3;
fn density(t: f32) -> f32 { return -log2(max(t / 65535.0, 1e-5)) * LOG10_2; }
@compute @workgroup_size(16, 16)
fn main(@builtin(global_invocation_id) g: vec3u) {
  if (g.x >= u.tw || g.y >= u.th) { return; }
  let s = ((u.y0 + g.y) * u.W + u.x0 + g.x) * 3u;
  let n = u.tw * u.th;
  let i = g.y * u.tw + g.x;
  dst[i] = (density(sample(s)) - u.m0) / DENSITY_PER_INPUT_UNIT;
  dst[n + i] = (density(sample(s + 1u)) - u.m1) / DENSITY_PER_INPUT_UNIT;
  dst[2u * n + i] = (density(sample(s + 2u)) - u.m2) / DENSITY_PER_INPUT_UNIT;
  dst[6u * n + i] = u.sc;
}
