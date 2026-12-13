// SPDX-License-Identifier: GPL-2.0-or-later
@group(0) @binding(1) var<storage, read> weights: array<f32>;
@group(0) @binding(2) var<storage, read> pooled: array<f32>;
@group(0) @binding(3) var<storage, read_write> logits: array<f32>;
@compute @workgroup_size(1)
fn main() {
  for (var out = 0u; out < layer.output_channels; out++) {
    var sum = weights[layer.biases_at + out];
    for (var i = 0u; i < layer.input_channels; i++) {
      sum += weights[layer.weights_at + out * layer.input_channels + i] * pooled[i];
    }
    logits[out] = sum;
  }
}
