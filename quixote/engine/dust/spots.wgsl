// SPDX-License-Identifier: GPL-2.0-or-later
struct U { W: u32, rows: u32, top: u32, H: u32, liftTop: u32, inTop: u32, out0: u32, outRows: u32, r: u32, opencvEllipseBits: u32 }
@group(0) @binding(0) var<uniform> u: U;
const MIN_SPOT_PIXELS = 6;
const SPOT_WALK_RADIUS = 5;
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
  var qx = array<i32, MIN_SPOT_PIXELS>();
  var qy = array<i32, MIN_SPOT_PIXELS>();
  seen[1] = 1u << 28u;
  var head = 0;
  var tail = 1;
  var count = 1;
  loop {
    if (count >= MIN_SPOT_PIXELS || head >= tail) { break; }
    let cx = qx[head];
    let cy = qy[head];
    head++;
    for (var dy = -1; dy <= 1; dy++) {
      for (var dx = -1; dx <= 1; dx++) {
        let nx = cx + dx;
        let ny = cy + dy;
        if ((dx == 0 && dy == 0) || abs(nx) > SPOT_WALK_RADIUS || abs(ny) > SPOT_WALK_RADIUS || count >= MIN_SPOT_PIXELS) { continue; }
        let bit = u32((ny + SPOT_WALK_RADIUS) * (2 * SPOT_WALK_RADIUS + 1) + nx + SPOT_WALK_RADIUS);
        if ((seen[bit >> 5u] & (1u << (bit & 31u))) != 0u) { continue; }
        if (!on(i32(g.x) + nx, i32(g.y) + ny)) { continue; }
        seen[bit >> 5u] |= 1u << (bit & 31u);
        if (tail < MIN_SPOT_PIXELS) { qx[tail] = nx; qy[tail] = ny; tail++; }
        count++;
      }
    }
  }
  o[i] = select(0.0, 1.0, count >= MIN_SPOT_PIXELS);
}
