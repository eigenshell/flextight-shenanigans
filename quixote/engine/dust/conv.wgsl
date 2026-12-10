// SPDX-License-Identifier: GPL-2.0-or-later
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
}
