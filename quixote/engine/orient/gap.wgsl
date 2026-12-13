// SPDX-License-Identifier: GPL-2.0-or-later
@group(0) @binding(1) var<storage, read> input: array<f32>;
@group(0) @binding(2) var<storage, read_write> pooled: array<f32>;
@compute @workgroup_size(64)
fn main(@builtin(global_invocation_id) id: vec3u) {
  let channel = id.x;
  if (channel >= layer.input_channels) { return; }
  let count = layer.input_side * layer.input_side;
  let plane = channel * count;
  var sum = 0.0;
  for (var i = 0u; i < count; i++) { sum += input[plane + i]; }
  pooled[channel] = sum / f32(count);
}
