// SPDX-License-Identifier: GPL-2.0-or-later
@group(0) @binding(1) var<storage, read> weights: array<f32>;
@group(0) @binding(2) var<storage, read> input: array<f32>;
@group(0) @binding(3) var<storage, read_write> output: array<f32>;
@compute @workgroup_size(8, 8, 1)
fn main(@builtin(global_invocation_id) id: vec3u) {
  let x = id.x;
  let y = id.y;
  let out_channel = id.z;
  if (x >= layer.output_side || y >= layer.output_side || out_channel >= layer.output_channels) { return; }
  let side = i32(layer.input_side);
  let kernel = layer.kernel_side;
  let pad = i32(kernel / 2u);
  var sum = weights[layer.biases_at + out_channel];
  for (var in_channel = 0u; in_channel < layer.input_channels; in_channel++) {
    let plane = in_channel * layer.input_side * layer.input_side;
    let taps = layer.weights_at + (out_channel * layer.input_channels + in_channel) * kernel * kernel;
    for (var ky = 0u; ky < kernel; ky++) {
      let iy = i32(y * layer.stride + ky) - pad;
      if (iy < 0 || iy >= side) { continue; }
      for (var kx = 0u; kx < kernel; kx++) {
        let ix = i32(x * layer.stride + kx) - pad;
        if (ix < 0 || ix >= side) { continue; }
        sum += weights[taps + ky * kernel + kx] * input[plane + u32(iy) * layer.input_side + u32(ix)];
      }
    }
  }
  if (layer.relu != 0u) { sum = max(sum, 0.0); }
  output[(out_channel * layer.output_side + y) * layer.output_side + x] = sum;
}
