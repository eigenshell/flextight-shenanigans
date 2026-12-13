// SPDX-License-Identifier: GPL-2.0-or-later
@group(0) @binding(1) var<storage, read> logits: array<f32>;
@group(0) @binding(2) var<storage, read_write> probabilities: array<f32>;
@compute @workgroup_size(1)
fn main() {
  var largest = logits[0];
  for (var k = 1u; k < layer.output_channels; k++) { largest = max(largest, logits[k]); }
  var total = 0.0;
  for (var k = 0u; k < layer.output_channels; k++) { total += exp(logits[k] - largest); }
  for (var k = 0u; k < layer.output_channels; k++) { probabilities[k] = exp(logits[k] - largest) / total; }
}
