// SPDX-License-Identifier: GPL-2.0-or-later
struct U { tw: u32, th: u32, cx: u32, cy: u32, cw: u32, ch: u32, W: u32, fx: u32, row: u32, hw: u32, hb: u32 }
const DENSITY_PER_OUTPUT_UNIT = 0.1;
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
  let d = softplusBeta1Threshold20 * DENSITY_PER_OUTPUT_UNIT;
  lift[(u.row + g.y) * u.W + u.fx + g.x] = vec2u(pack2x16float(d.xy), pack2x16float(vec2f(d.z, 0.0)));
}
