// SPDX-License-Identifier: GPL-2.0-or-later
struct Layer {
  input_side: u32, output_side: u32, input_channels: u32, output_channels: u32,
  kernel_side: u32, stride: u32, relu: u32, weights_at: u32,
  biases_at: u32, unused_9: u32, unused_10: u32, unused_11: u32,
  unused_12: u32, unused_13: u32, unused_14: u32, unused_15: u32,
}
@group(0) @binding(0) var<uniform> layer: Layer;
