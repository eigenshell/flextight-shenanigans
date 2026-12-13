// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
self.QxGpu = (() => {
  const GPU_STOPPED = "the graphics card stopped responding: try again";
  const gpuError = (plainText, detail) => Object.assign(new Error(plainText), { detail });
  const SCALES = 5;
  const HALO_ROWS = 64;
  const BAND_ROWS_LEAST_SO_KEPT_ROWS_ARE_UNWRITTEN = HALO_ROWS;
  const GROUP_SIDE = 16;
  const BAND_GPU_MEMORY_BYTES_MOST = 768 * 1024 * 1024;
  const PLANES_PER_BAND = 11;

  const SHADER = `
struct Pass {
  width: u32, rows: u32, spacing: i32, threshold: f32,
  slope: vec4f, offset: vec4f,
}
@group(0) @binding(0) var<uniform> pass_: Pass;
@group(0) @binding(1) var<storage, read_write> rgb: array<f32>;
@group(0) @binding(2) var<storage, read_write> luminance: array<f32>;
@group(0) @binding(3) var<storage, read_write> chroma1: array<f32>;
@group(0) @binding(4) var<storage, read_write> chroma2: array<f32>;
@group(0) @binding(5) var<storage, read_write> plane: array<f32>;
@group(0) @binding(6) var<storage, read_write> coarse: array<f32>;
@group(0) @binding(7) var<storage, read_write> vertical_sum: array<f32>;
@group(0) @binding(8) var<storage, read_write> smoothed: array<f32>;
@group(0) @binding(9) var<storage, read_write> total: array<f32>;

const B3_EDGE = 0.0625;
const B3_NEAR = 0.25;
const B3_MIDDLE = 0.375;
const INVERSE_SQRT3 = 0.57735026918962576;
const INVERSE_SQRT2 = 0.70710678118654752;
const INVERSE_SQRT6 = 0.40824829046386302;

fn is_outside(id: vec3u) -> bool {
  return id.x >= pass_.width || id.y >= pass_.rows;
}

fn zero_when_nan_or_inf_by_bits(value: f32) -> f32 {
  if ((bitcast<u32>(value) & 0x7f800000u) == 0x7f800000u) { return 0.0; }
  return value;
}

fn stabilise_variance_by_generalised_anscombe(value: f32, channel: u32) -> f32 {
  let slope = pass_.slope[channel];
  let offset = pass_.offset[channel];
  if (slope > 0.0) {
    let inside = slope * value + 0.375 * slope * slope + offset;
    return 2.0 / slope * sqrt(max(inside, 0.0));
  }
  return value / sqrt(offset);
}

fn unstabilise_variance_closed_form_unbiased(z: f32, channel: u32) -> f32 {
  let slope = pass_.slope[channel];
  let offset = pass_.offset[channel];
  if (!(slope > 0.0)) { return z * sqrt(offset); }
  let c = sqrt(1.5);
  let sigma2 = offset / (slope * slope);
  var expected = 0.0;
  if (z > 2.0 * sqrt(0.375)) {
    let r = 1.0 / z;
    expected = max(0.25 * z * z + 0.25 * c * r - 1.375 * r * r +
                   0.625 * c * r * r * r - 0.125 - sigma2, 0.0);
  }
  return expected * slope;
}

@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn split_rgb_into_stabilised_opponent_planes(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let index = id.y * pass_.width + id.x;
  var values: vec3f;
  for (var channel = 0u; channel < 3u; channel++) {
    let finite = zero_when_nan_or_inf_by_bits(rgb[3u * index + channel]);
    values[channel] = stabilise_variance_by_generalised_anscombe(finite, channel);
  }
  luminance[index] = (values.r + values.g + values.b) * INVERSE_SQRT3;
  chroma1[index] = (values.r - values.b) * INVERSE_SQRT2;
  chroma2[index] = (values.r - 2.0 * values.g + values.b) * INVERSE_SQRT6;
}

@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn join_opponent_planes_into_unstabilised_rgb(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let index = id.y * pass_.width + id.x;
  let y = luminance[index] * INVERSE_SQRT3;
  let c1 = chroma1[index] * INVERSE_SQRT2;
  let c2 = chroma2[index] * INVERSE_SQRT6;
  let values = vec3f(y + c1 + c2, y - 2.0 * c2, y - c1 + c2);
  for (var channel = 0u; channel < 3u; channel++) {
    rgb[3u * index + channel] = unstabilise_variance_closed_form_unbiased(values[channel], channel);
  }
}

fn reflect_not_repeating_the_edge(index: i32, count: i32) -> i32 {
  if (index < 0) { return -index; }
  if (index >= count) { return 2 * count - 2 - index; }
  return index;
}

fn shrink(detail: f32, threshold: f32) -> f32 {
  if (detail > threshold) { return detail - threshold; }
  if (detail < -threshold) { return detail + threshold; }
  return 0.0;
}

@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn begin_shrink_with_the_plane_as_c0_and_a_zero_total(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let index = id.y * pass_.width + id.x;
  coarse[index] = zero_when_nan_or_inf_by_bits(plane[index]);
  total[index] = 0.0;
}

@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn smooth_vertical(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let width = pass_.width;
  let rows = i32(pass_.rows);
  let y = i32(id.y);
  let s = pass_.spacing;
  vertical_sum[id.y * width + id.x] =
    B3_EDGE * coarse[u32(reflect_not_repeating_the_edge(y - 2 * s, rows)) * width + id.x] +
    B3_NEAR * coarse[u32(reflect_not_repeating_the_edge(y - s, rows)) * width + id.x] +
    B3_MIDDLE * coarse[id.y * width + id.x] +
    B3_NEAR * coarse[u32(reflect_not_repeating_the_edge(y + s, rows)) * width + id.x] +
    B3_EDGE * coarse[u32(reflect_not_repeating_the_edge(y + 2 * s, rows)) * width + id.x];
}

@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn smooth_horizontal_then_add_the_shrunk_detail(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let width = i32(pass_.width);
  let row = id.y * pass_.width;
  let x = i32(id.x);
  let s = pass_.spacing;
  let index = row + id.x;
  let value =
    B3_EDGE * vertical_sum[row + u32(reflect_not_repeating_the_edge(x - 2 * s, width))] +
    B3_NEAR * vertical_sum[row + u32(reflect_not_repeating_the_edge(x - s, width))] +
    B3_MIDDLE * vertical_sum[index] +
    B3_NEAR * vertical_sum[row + u32(reflect_not_repeating_the_edge(x + s, width))] +
    B3_EDGE * vertical_sum[row + u32(reflect_not_repeating_the_edge(x + 2 * s, width))];
  smoothed[index] = value;
  total[index] += shrink(coarse[index] - value, pass_.threshold);
}

@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn finish_shrink_adding_the_last_smooth_plane(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let index = id.y * pass_.width + id.x;
  plane[index] = total[index] + coarse[index];
}
`;


  const JPEG_GROUP = 64;
  const JPEG_TABLES_BYTES = 2 * 64 * 4 + 2 * 256 * 4;
  const JPEG_SHADER = `
struct Band { width: u32, blocks_across: u32, block_count: u32, unused: u32 }
@group(0) @binding(0) var<uniform> band: Band;
@group(0) @binding(1) var<storage, read> rgb: array<u32>;
@group(0) @binding(2) var<storage, read> tables: array<u32>;
@group(0) @binding(3) var<storage, read_write> coefficients: array<u32>;

const ZIGZAG = array<u32, 64>(0u, 1u, 8u, 16u, 9u, 2u, 3u, 10u, 17u, 24u, 32u, 25u, 18u, 11u, 4u, 5u, 12u, 19u, 26u, 33u, 40u, 48u, 41u, 34u, 27u, 20u, 13u, 6u, 7u, 14u, 21u, 28u, 35u, 42u, 49u, 56u, 57u, 50u, 43u, 36u, 29u, 22u, 15u, 23u, 30u, 37u, 44u, 51u, 58u, 59u, 52u, 45u, 38u, 31u, 39u, 46u, 53u, 60u, 61u, 54u, 47u, 55u, 62u, 63u);
const CODE_BITS_AT = 128u;
const SYMBOL_SIXTEEN_ZEROS = 240u;
const SYMBOL_END_OF_BLOCK = 0u;
const LEVEL_SHIFT = 128;
const DCT_OUTPUT_SCALE = 8;
const DERING_OVERSHOOT_MAX = 31;
const DERING_OVERSHOOT_PER_DC_STEP = 2;
const SAMPLE_CEILING_AFTER_LEVEL_SHIFT = 127;
const SAMPLE_FLOOR_NEGATED_AFTER_LEVEL_SHIFT = 128;
const TRELLIS_LAMBDA_NUMERATOR = 27554.493735033717;
const TRELLIS_LAMBDA_TEXTURE_KNEE = 92681.90002368316;
const LARGEST_AC_MAGNITUDE_IN_TEN_BITS = 1023;
const LARGEST_AC_RATE_SAVING_BITS = 26.0;
const NO_PATH = -1;
const UNREACHED = 3.0e38;

var<private> samples: array<i32, 64>;
var<private> cost: array<f32, 64>;
var<private> previous_of: array<i32, 64>;
var<private> value_of: array<i32, 64>;
var<private> zeroed_through: array<f32, 64>;
var<private> quantised: array<i32, 64>;

fn byte_at(index: u32) -> i32 {
  return i32((rgb[index >> 2u] >> ((index & 3u) * 8u)) & 255u);
}

fn ycbcr(component: u32, red: i32, green: i32, blue: i32) -> i32 {
  if (component == 0u) {
    return (19595 * red + 38470 * green + 7471 * blue + 32768) >> 16u;
  }
  if (component == 1u) {
    return (-11059 * red - 21709 * green + 32768 * blue + (128 << 16u) + 32767) >> 16u;
  }
  return (32768 * red - 27439 * green - 5329 * blue + (128 << 16u) + 32767) >> 16u;
}

fn zigzag_sample(position: i32) -> i32 {
  return samples[ZIGZAG[u32(clamp(position, 0, 63))]];
}

fn catmull_rom(before: f32, start: f32, end: f32, after: f32, position: f32,
               run_length: f32) -> f32 {
  let start_tangent = (end - before) * run_length;
  let end_tangent = (after - start) * run_length;
  let squared = position * position;
  let cubed = squared * position;
  return start * (2.0 * cubed - 3.0 * squared + 1.0) +
         end * (-2.0 * cubed + 3.0 * squared) +
         start_tangent * (cubed - 2.0 * squared + position) +
         end_tangent * (cubed - squared);
}

fn overshoot_runs_at_ceiling(ceiling: i32, dc_step: i32) {
  var sum = 0;
  var at_ceiling = 0;
  for (var index = 0u; index < 64u; index++) {
    sum += samples[index];
    if (samples[index] >= ceiling) { at_ceiling++; }
  }
  if (at_ceiling == 0 || at_ceiling == 64) { return; }
  var overshoot = min(DERING_OVERSHOOT_PER_DC_STEP * dc_step, DERING_OVERSHOOT_MAX);
  overshoot = min(overshoot, (ceiling * 64 - sum) / at_ceiling);
  let highest = ceiling + overshoot;
  var position = 0;
  while (position < 64) {
    if (zigzag_sample(position) < ceiling) {
      position++;
      continue;
    }
    let start = position;
    while (position < 64 && zigzag_sample(position) >= ceiling) { position++; }
    let end = position;
    let before = zigzag_sample(start - 1);
    let after = zigzag_sample(end);
    var start_slope = max(before - zigzag_sample(start - 2), ceiling - before);
    var end_slope = max(after - zigzag_sample(end + 1), ceiling - after);
    if (start == 0) { start_slope = end_slope; }
    if (end == 64) { end_slope = start_slope; }
    let run_length = end - start;
    let step = 1.0 / f32(run_length + 1);
    for (var index = 0; index < run_length; index++) {
      let raised = i32(ceil(catmull_rom(f32(ceiling - start_slope), f32(ceiling),
                                        f32(ceiling), f32(ceiling - end_slope),
                                        step * f32(index + 1), f32(run_length))));
      samples[ZIGZAG[u32(start + index)]] = clamp(raised, ceiling, highest);
    }
  }
}

fn negate_samples() {
  for (var index = 0u; index < 64u; index++) { samples[index] = -samples[index]; }
}

fn rounded_shift_right(value: i32, bits: u32) -> i32 {
  return (value + (1 << (bits - 1u))) >> bits;
}

fn transform_line(first: u32, stride: u32, is_columns: bool) {
  let shift = select(11u, 15u, is_columns);
  let p0 = samples[first]; let p1 = samples[first + stride];
  let p2 = samples[first + 2u * stride]; let p3 = samples[first + 3u * stride];
  let p4 = samples[first + 4u * stride]; let p5 = samples[first + 5u * stride];
  let p6 = samples[first + 6u * stride]; let p7 = samples[first + 7u * stride];
  let t0 = p0 + p7; var t7 = p0 - p7;
  let t1 = p1 + p6; var t6 = p1 - p6;
  let t2 = p2 + p5; var t5 = p2 - p5;
  let t3 = p3 + p4; var t4 = p3 - p4;
  let t10 = t0 + t3; let t13 = t0 - t3;
  let t11 = t1 + t2; let t12 = t1 - t2;
  if (is_columns) {
    samples[first] = rounded_shift_right(t10 + t11, 2u);
    samples[first + 4u * stride] = rounded_shift_right(t10 - t11, 2u);
  } else {
    samples[first] = (t10 + t11) * 4;
    samples[first + 4u * stride] = (t10 - t11) * 4;
  }
  let even = (t12 + t13) * 4433;
  samples[first + 2u * stride] = rounded_shift_right(even + t13 * 6270, shift);
  samples[first + 6u * stride] = rounded_shift_right(even - t12 * 15137, shift);
  var z1 = t4 + t7;
  var z2 = t5 + t6;
  var z3 = t4 + t6;
  var z4 = t5 + t7;
  let z5 = (z3 + z4) * 9633;
  t4 *= 2446; t5 *= 16819; t6 *= 25172; t7 *= 12299;
  z1 *= -7373; z2 *= -20995; z3 *= -16069; z4 *= -3196;
  z3 += z5; z4 += z5;
  samples[first + 7u * stride] = rounded_shift_right(t4 + z1 + z3, shift);
  samples[first + 5u * stride] = rounded_shift_right(t5 + z2 + z4, shift);
  samples[first + 3u * stride] = rounded_shift_right(t6 + z2 + z3, shift);
  samples[first + stride] = rounded_shift_right(t7 + z1 + z4, shift);
}

fn quantisation_at(table: u32, natural: u32) -> i32 {
  return bitcast<i32>(tables[table * 64u + natural]);
}

fn code_bits(table: u32, symbol: u32) -> f32 {
  return f32(tables[CODE_BITS_AT + table * 256u + symbol]);
}

fn count_magnitude_bits(value: i32) -> u32 {
  return 32u - countLeadingZeros(u32(abs(value)));
}

fn rate_bits(table: u32, zero_run: u32, bits: u32) -> f32 {
  return f32(zero_run / 16u) * code_bits(table, SYMBOL_SIXTEEN_ZEROS) +
         code_bits(table, ((zero_run % 16u) << 4u) + bits) + f32(bits);
}

fn divide_rounding_half_away_from_zero(value: i32, divisor: i32) -> i32 {
  if (value < 0) { return -((-value + divisor / 2) / divisor); }
  return (value + divisor / 2) / divisor;
}

fn quantise_by_trellis(table: u32) {
  for (var index = 0u; index < 64u; index++) { quantised[index] = 0; }
  quantised[0] = divide_rounding_half_away_from_zero(
    samples[0], quantisation_at(table, 0u) * DCT_OUTPUT_SCALE);
  var energy = 0.0;
  for (var index = 1u; index < 64u; index++) {
    let unscaled = f32(samples[index]) / f32(DCT_OUTPUT_SCALE);
    energy += unscaled * unscaled;
  }
  let lambda = TRELLIS_LAMBDA_NUMERATOR / (TRELLIS_LAMBDA_TEXTURE_KNEE + energy / 63.0);
  cost[0] = 0.0;
  previous_of[0] = NO_PATH;
  zeroed_through[0] = 0.0;
  var candidate_value: array<i32, 10>;
  var candidate_bits: array<u32, 10>;
  var candidate_distortion: array<f32, 10>;
  for (var position = 1; position < 64; position++) {
    let natural = ZIGZAG[u32(position)];
    let magnitude = abs(f32(samples[natural]));
    let quantisation = f32(quantisation_at(table, natural));
    let step = quantisation * f32(DCT_OUTPUT_SCALE);
    let weight = lambda / (quantisation * quantisation);
    zeroed_through[position] = zeroed_through[position - 1] + magnitude * magnitude * weight;
    cost[position] = UNREACHED;
    previous_of[position] = NO_PATH;
    value_of[position] = 0;
    var rounded = i32((magnitude + step / 2.0) / step);
    if (rounded == 0) { continue; }
    rounded = min(rounded, LARGEST_AC_MAGNITUDE_IN_TEN_BITS);
    var candidate_count = 0u;
    for (var bits = count_magnitude_bits(rounded); bits >= 1u; bits--) {
      let value = select((1 << bits) - 1, rounded, candidate_count == 0u);
      let error = magnitude - f32(value) * step;
      let distortion = error * error * weight;
      if (candidate_count > 0u &&
          distortion >= candidate_distortion[0] + LARGEST_AC_RATE_SAVING_BITS) {
        break;
      }
      candidate_value[candidate_count] = value;
      candidate_bits[candidate_count] = bits;
      candidate_distortion[candidate_count] = distortion;
      candidate_count++;
    }
    for (var previous = position - 1; previous >= 0; previous--) {
      if (previous_of[previous] == NO_PATH && previous != 0) { continue; }
      let zeroed_between = zeroed_through[position - 1] - zeroed_through[previous];
      if (zeroed_between >= cost[position]) { break; }
      let reaching = cost[previous] + zeroed_between;
      let zero_run = u32(position - previous - 1);
      for (var index = 0u; index < candidate_count; index++) {
        let total = reaching + candidate_distortion[index] +
                    rate_bits(table, zero_run, candidate_bits[index]);
        if (total < cost[position]) {
          cost[position] = total;
          previous_of[position] = previous;
          value_of[position] = candidate_value[index];
        }
      }
    }
  }
  var best_last = 0;
  var best_total = UNREACHED;
  for (var last = 0; last < 64; last++) {
    if (last != 0 && previous_of[last] == NO_PATH) { continue; }
    var total = cost[last] + zeroed_through[63] - zeroed_through[last];
    if (last < 63) { total += code_bits(table, SYMBOL_END_OF_BLOCK); }
    if (total < best_total) {
      best_total = total;
      best_last = last;
    }
  }
  var position = best_last;
  while (position != 0) {
    let natural = ZIGZAG[u32(position)];
    quantised[natural] = select(value_of[position], -value_of[position], samples[natural] < 0);
    position = previous_of[position];
  }
}

@compute @workgroup_size(${JPEG_GROUP})
fn quantise_blocks(@builtin(global_invocation_id) id: vec3u) {
  let block_and_component = id.x;
  if (block_and_component >= band.block_count * 3u) { return; }
  let component = block_and_component % 3u;
  let block = block_and_component / 3u;
  let block_x = block % band.blocks_across;
  let block_row = block / band.blocks_across;
  let table = select(1u, 0u, component == 0u);
  for (var y = 0u; y < 8u; y++) {
    let row = (block_row * 8u + y) * band.width * 3u;
    for (var x = 0u; x < 8u; x++) {
      let column = min(block_x * 8u + x, band.width - 1u);
      let at = row + column * 3u;
      samples[y * 8u + x] = ycbcr(component, byte_at(at), byte_at(at + 1u),
                                  byte_at(at + 2u)) - LEVEL_SHIFT;
    }
  }
  let dc_step = quantisation_at(table, 0u);
  overshoot_runs_at_ceiling(SAMPLE_CEILING_AFTER_LEVEL_SHIFT, dc_step);
  negate_samples();
  overshoot_runs_at_ceiling(SAMPLE_FLOOR_NEGATED_AFTER_LEVEL_SHIFT, dc_step);
  negate_samples();
  for (var line = 0u; line < 8u; line++) { transform_line(line * 8u, 1u, false); }
  for (var line = 0u; line < 8u; line++) { transform_line(line, 8u, true); }
  quantise_by_trellis(table);
  let out = block_and_component * 32u;
  for (var pair = 0u; pair < 32u; pair++) {
    coefficients[out + pair] = (bitcast<u32>(quantised[2u * pair]) & 0xFFFFu) |
                               (bitcast<u32>(quantised[2u * pair + 1u]) << 16u);
  }
}
`;

  const DEVELOP_GROUP = 64;
  const DEVELOP_BAND_ROWS = 128;
  const DEVELOP_DISPATCH_GROUPS_MOST = 65535;
  const FILM_TO_LINEAR_VALUES = 3 * 15591;
  const CUBE_VALUES = 25 * 25 * 25 * 3;
  const MAX_CHROMA_VALUES = 129 * 257;
  const OUTPUT_CURVE_VALUES = 16384;
  const DEVELOP_FRAME_UNIFORM_BYTES = 64 + 16 + 4 * 48;
  const DEVELOP_SHADER = `
struct Frame {
  width: u32, row_count: u32, first_row: u32, thumb_width: u32,
  has_colour_stage: u32, is_black_and_white: u32, is_clip_only: u32, band_bytes: u32,
  film_at: u32, cube_at: u32, target_chroma_at: u32, rec2020_chroma_at: u32,
  curve_at: u32, first_column_at: u32, words_across: u32, unused: u32,
  bw_weights: vec4f,
  scanner_to_rec2020: array<vec4f, 3>,
  rec2020_to_target: array<vec4f, 3>,
  target_to_xyz: array<vec4f, 3>,
  xyz_to_target: array<vec4f, 3>,
}
@group(0) @binding(0) var<uniform> frame: Frame;
@group(0) @binding(1) var<storage, read> tables: array<f32>;
@group(0) @binding(2) var<storage, read> transmittance: array<f32>;
@group(0) @binding(3) var<storage, read_write> printed: array<f32>;
@group(0) @binding(4) var<storage, read_write> thumb_sums: array<f32>;
@group(0) @binding(5) var<storage, read_write> rgb8: array<u32>;

const INPUT_SHIFT = 13u;
const INPUT_FIRST_KEY = 114725u;
const INPUT_SIZE = 15591u;
const INPUT_FRACTION_MASK = 0x1fffu;
const TRANSMITTANCE_FLOOR_BITS = 0x3804a2b3u;
const MAX_TRANSMITTANCE_BITS = 0x3fa147aeu;
const INFINITY_BITS = 0x7f800000u;
const ONE_BITS = 0x3f800000u;
const PRINT_CURVE_LAST = 16383u;
const CUBE_SIDE = 25u;
const CUBE_LAST_CORNER = 23u;
const OUTPUT_CURVE_LAST = 16383u;
const LIGHTNESS_STEPS = 128.0;
const HUE_STEPS = 256.0;
const HUE_COLUMNS = 257u;
const TWO_PI = 6.283185307179586;
const KNEE_SHARE_OF_BOUNDARY = 0.8;
const GREY_MAX_CHROMA = 1e-5;
const ACES_POWER = 1.2;
const DITHER_UNIFORM_BITS_SCALE = 1.0 / 16777216.0;

const OKLAB_M1 = array<vec3f, 3>(
  vec3f(0.8190224426, 0.3619062605, -0.1288737860),
  vec3f(0.0329836559, 0.9292868603, 0.0361446659),
  vec3f(0.0481771938, 0.2642395277, 0.6335478283));
const OKLAB_M2 = array<vec3f, 3>(
  vec3f(0.2104542553, 0.7936177850, -0.0040720468),
  vec3f(1.9779984951, -2.4285922050, 0.4505937099),
  vec3f(0.0259040371, 0.7827717662, -0.8086757660));
const LAB_TO_LMS = array<vec3f, 3>(
  vec3f(0.9999999984505199, 0.39633779217376786, 0.21580375806075877),
  vec3f(1.0000000088817607, -0.10556134232365634, -0.063854174771705893),
  vec3f(1.0000000546724108, -0.089484182094965753, -1.2914855378640917));
const LMS_TO_XYZ = array<vec3f, 3>(
  vec3f(1.2268798683314697, -0.55781499359524622, 0.28139105244024526),
  vec3f(-0.040575747350531759, 1.1122868053781236, -0.071711058134508787),
  vec3f(-0.076372944091338227, -0.42149332243093923, 1.5869240173438854));

fn is_finite_by_bits(value: f32) -> bool {
  return (bitcast<u32>(value) & INFINITY_BITS) != INFINITY_BITS;
}

fn is_all_finite(value: vec3f) -> bool {
  return is_finite_by_bits(value.x) && is_finite_by_bits(value.y) && is_finite_by_bits(value.z);
}

fn is_above_zero_and_not_nan(value: f32) -> bool {
  let bits = bitcast<u32>(value);
  return bits != 0u && bits <= INFINITY_BITS;
}

fn times_rows(rows: array<vec3f, 3>, v: vec3f) -> vec3f {
  return vec3f(rows[0].x * v.x + rows[0].y * v.y + rows[0].z * v.z,
               rows[1].x * v.x + rows[1].y * v.y + rows[1].z * v.z,
               rows[2].x * v.x + rows[2].y * v.y + rows[2].z * v.z);
}

fn times_frame_rows(rows: array<vec4f, 3>, v: vec3f) -> vec3f {
  return times_rows(array<vec3f, 3>(rows[0].xyz, rows[1].xyz, rows[2].xyz), v);
}

fn look_up_film_between_nodes_clamped_by_bits(channel: u32, value: f32) -> f32 {
  var bits = bitcast<u32>(value);
  if (bits > INFINITY_BITS || bits < TRANSMITTANCE_FLOOR_BITS) { bits = TRANSMITTANCE_FLOOR_BITS; }
  if (bits > MAX_TRANSMITTANCE_BITS) { bits = MAX_TRANSMITTANCE_BITS; }
  let node = (bits >> INPUT_SHIFT) - INPUT_FIRST_KEY;
  let fraction = f32(bits & INPUT_FRACTION_MASK) * (1.0 / f32(INPUT_FRACTION_MASK + 1u));
  let at = frame.film_at + channel * INPUT_SIZE + node;
  return tables[at] + (tables[at + 1u] - tables[at]) * fraction;
}

fn print_curve_entry_clip_of_square(index: u32) -> f32 {
  let square_root = f32(index) / f32(PRINT_CURVE_LAST);
  return min(square_root * square_root, 1.0);
}

fn look_up_print_curve(value: f32) -> f32 {
  if (!is_above_zero_and_not_nan(value)) { return print_curve_entry_clip_of_square(0u); }
  if (value >= 1.0) { return print_curve_entry_clip_of_square(PRINT_CURVE_LAST); }
  let position = sqrt(value) * f32(PRINT_CURVE_LAST);
  let index = min(u32(position), PRINT_CURVE_LAST - 1u);
  let below = print_curve_entry_clip_of_square(index);
  return below + (print_curve_entry_clip_of_square(index + 1u) - below) * (position - f32(index));
}

fn cube_node(corner: vec3u) -> vec3f {
  let at = frame.cube_at + 3u * ((corner.z * CUBE_SIDE + corner.y) * CUBE_SIDE + corner.x);
  return vec3f(tables[at], tables[at + 1u], tables[at + 2u]);
}

fn clamp_unit_keeping_nan_out(value: f32) -> f32 {
  if (!is_above_zero_and_not_nan(value)) { return 0.0; }
  if (bitcast<u32>(value) >= ONE_BITS) { return 1.0; }
  return value;
}

fn finish_colour_stage_through_cube_tetrahedral(colour: vec3f) -> vec3f {
  var position: vec3f;
  for (var k = 0u; k < 3u; k++) {
    var value = colour[k];
    if (!is_above_zero_and_not_nan(value)) { value = 0.0; }
    if (value > 1.0) { value = 1.0; }
    position[k] = sqrt(value) * f32(CUBE_SIDE - 1u);
  }
  let corner = min(vec3u(position), vec3u(CUBE_LAST_CORNER));
  let fraction = position - vec3f(corner);
  let r = fraction.x;
  let g = fraction.y;
  let b = fraction.z;
  let c000 = cube_node(corner);
  let c111 = cube_node(corner + vec3u(1u, 1u, 1u));
  var out: vec3f;
  if (r >= g) {
    if (g >= b) {
      let c100 = cube_node(corner + vec3u(1u, 0u, 0u));
      let c110 = cube_node(corner + vec3u(1u, 1u, 0u));
      out = c000 + r * (c100 - c000) + g * (c110 - c100) + b * (c111 - c110);
    } else if (r >= b) {
      let c100 = cube_node(corner + vec3u(1u, 0u, 0u));
      let c101 = cube_node(corner + vec3u(1u, 0u, 1u));
      out = c000 + r * (c100 - c000) + b * (c101 - c100) + g * (c111 - c101);
    } else {
      let c001 = cube_node(corner + vec3u(0u, 0u, 1u));
      let c101 = cube_node(corner + vec3u(1u, 0u, 1u));
      out = c000 + b * (c001 - c000) + r * (c101 - c001) + g * (c111 - c101);
    }
  } else {
    if (b > g) {
      let c001 = cube_node(corner + vec3u(0u, 0u, 1u));
      let c011 = cube_node(corner + vec3u(0u, 1u, 1u));
      out = c000 + b * (c001 - c000) + g * (c011 - c001) + r * (c111 - c011);
    } else if (b > r) {
      let c010 = cube_node(corner + vec3u(0u, 1u, 0u));
      let c011 = cube_node(corner + vec3u(0u, 1u, 1u));
      out = c000 + g * (c010 - c000) + b * (c011 - c010) + r * (c111 - c011);
    } else {
      let c010 = cube_node(corner + vec3u(0u, 1u, 0u));
      let c110 = cube_node(corner + vec3u(1u, 1u, 0u));
      out = c000 + g * (c010 - c000) + r * (c110 - c010) + b * (c111 - c110);
    }
  }
  for (var k = 0u; k < 3u; k++) {
    var value = out[k];
    if (!is_above_zero_and_not_nan(value)) { value = 0.0; }
    if (value > 1.0) { value = 1.0; }
    out[k] = value;
  }
  return out;
}

fn print_pixel_then_its_finish_colour_stage(source: vec3f) -> vec3f {
  var out: vec3f;
  if (frame.is_black_and_white != 0u) {
    let w = frame.bw_weights;
    let luminance = w.x * source.x + w.y * source.y + w.z * source.z;
    out = vec3f(look_up_print_curve(look_up_film_between_nodes_clamped_by_bits(1u, luminance)));
  } else {
    let linear = vec3f(look_up_film_between_nodes_clamped_by_bits(0u, source.x),
                       look_up_film_between_nodes_clamped_by_bits(1u, source.y),
                       look_up_film_between_nodes_clamped_by_bits(2u, source.z));
    let mixed = times_frame_rows(frame.scanner_to_rec2020, linear);
    out = vec3f(look_up_print_curve(mixed.x), look_up_print_curve(mixed.y),
                look_up_print_curve(mixed.z));
  }
  if (frame.has_colour_stage != 0u) { out = finish_colour_stage_through_cube_tetrahedral(out); }
  return out;
}

fn clamp_rgb(rgb: vec3f) -> vec3f {
  return vec3f(clamp_unit_keeping_nan_out(rgb.x), clamp_unit_keeping_nan_out(rgb.y),
               clamp_unit_keeping_nan_out(rgb.z));
}

fn cube_root(value: f32) -> f32 {
  return sign(value) * pow(abs(value), 1.0 / 3.0);
}

fn max_chroma_at(at: u32, row: u32, column: u32) -> f32 {
  return tables[at + row * HUE_COLUMNS + column];
}

fn look_up_max_chroma_bilinear(at: u32, lightness: f32, hue: f32) -> f32 {
  var x = lightness * LIGHTNESS_STEPS;
  var y = hue / TWO_PI * HUE_STEPS;
  if (!is_finite_by_bits(x) || !is_finite_by_bits(y)) { return 0.0; }
  y = y - floor(y / HUE_STEPS) * HUE_STEPS;
  x = clamp(x, 0.0, LIGHTNESS_STEPS);
  let row = min(u32(x), u32(LIGHTNESS_STEPS) - 1u);
  let column = min(u32(y), u32(HUE_STEPS) - 1u);
  let row_weight = x - f32(row);
  let column_weight = y - f32(column);
  return (1.0 - row_weight) * ((1.0 - column_weight) * max_chroma_at(at, row, column) +
                               column_weight * max_chroma_at(at, row, column + 1u)) +
         row_weight * ((1.0 - column_weight) * max_chroma_at(at, row + 1u, column) +
                       column_weight * max_chroma_at(at, row + 1u, column + 1u));
}

fn compress_chroma_aces(chroma: f32, knee: f32, source_max: f32, target_max: f32) -> f32 {
  let above_knee = chroma - knee;
  let source_room = source_max - knee;
  let target_room = target_max - knee;
  if (above_knee <= 0.0) { return chroma; }
  if (target_room <= 0.0) { return target_max; }
  if (source_room <= target_room) { return min(chroma, target_max); }
  let scale = source_room / pow(pow(source_room / target_room, ACES_POWER) - 1.0, 1.0 / ACES_POWER);
  return knee + above_knee / pow(1.0 + pow(above_knee / scale, ACES_POWER), 1.0 / ACES_POWER);
}

fn map_output_gamut_in_f32_where_the_c_is_in_double(rgb: vec3f) -> vec3f {
  if (!is_all_finite(rgb)) { return vec3f(0.0); }
  if (frame.is_clip_only != 0u) { return clamp_rgb(rgb); }
  let xyz = times_frame_rows(frame.target_to_xyz, rgb);
  let lms = times_rows(OKLAB_M1, xyz);
  let lab = times_rows(OKLAB_M2, vec3f(cube_root(lms.x), cube_root(lms.y), cube_root(lms.z)));
  let chroma = sqrt(lab.y * lab.y + lab.z * lab.z);
  let hue = atan2(lab.z, lab.y);
  if (!is_finite_by_bits(chroma) || !is_finite_by_bits(hue) || !is_finite_by_bits(lab.x)) {
    return vec3f(0.0);
  }
  let lightness = clamp(lab.x, 0.0, 1.0);
  let target_chroma = look_up_max_chroma_bilinear(frame.target_chroma_at, lightness, hue);
  let knee = KNEE_SHARE_OF_BOUNDARY * target_chroma;
  if (chroma <= knee || chroma <= GREY_MAX_CHROMA) { return clamp_rgb(rgb); }
  let source_chroma =
    max(look_up_max_chroma_bilinear(frame.rec2020_chroma_at, lightness, hue), chroma);
  let chroma_scale_keeping_hue_without_trigonometry =
    compress_chroma_aces(chroma, knee, source_chroma, target_chroma) / chroma;
  let scaled_a = lab.y * chroma_scale_keeping_hue_without_trigonometry;
  let scaled_b = lab.z * chroma_scale_keeping_hue_without_trigonometry;
  let back_lms = times_rows(LAB_TO_LMS, vec3f(lightness, scaled_a, scaled_b));
  let back_xyz = times_rows(LMS_TO_XYZ, back_lms * back_lms * back_lms);
  return clamp_rgb(times_frame_rows(frame.xyz_to_target, back_xyz));
}

fn encode(value: f32) -> f32 {
  let at = frame.curve_at;
  if (!is_above_zero_and_not_nan(value)) { return tables[at]; }
  if (value >= 1.0) { return tables[at + OUTPUT_CURVE_LAST]; }
  let position = sqrt(value) * f32(OUTPUT_CURVE_LAST);
  let index = u32(position);
  if (index >= OUTPUT_CURVE_LAST) { return tables[at + OUTPUT_CURVE_LAST]; }
  let fraction = position - f32(index);
  return tables[at + index] + fraction * (tables[at + index + 1u] - tables[at + index]);
}

fn apply_output_to_pixel(linear_rec2020: vec3f) -> vec3f {
  var rgb = linear_rec2020;
  if (!is_all_finite(rgb)) { rgb = vec3f(0.0); }
  let in_target = map_output_gamut_in_f32_where_the_c_is_in_double(
    times_frame_rows(frame.rec2020_to_target, rgb));
  return vec3f(encode(in_target.x), encode(in_target.y), encode(in_target.z));
}

fn hash_lowbias32(value: u32) -> u32 {
  var x = value;
  x ^= x >> 16u;
  x *= 0x7feb352du;
  x ^= x >> 15u;
  x *= 0x846ca68bu;
  x ^= x >> 16u;
  return x;
}

fn quantise_sample_with_tpdf_dither_by_sample_number(value: f32, sample: u32) -> u32 {
  if (!is_above_zero_and_not_nan(value)) { return 0u; }
  if (value >= 1.0) { return 255u; }
  let dither = (f32(hash_lowbias32(2u * sample) >> 8u) -
                f32(hash_lowbias32(2u * sample + 1u) >> 8u)) * DITHER_UNIFORM_BITS_SCALE;
  return u32(clamp(floor(value * 255.0 + 0.5 + dither), 0.0, 255.0));
}

fn pixel_value_at(id: vec3u) -> u32 {
  return (id.y * frame.width + id.x) * 3u;
}

@compute @workgroup_size(${DEVELOP_GROUP})
fn print_pixels(@builtin(global_invocation_id) id: vec3u) {
  if (id.x >= frame.width || id.y >= frame.row_count) { return; }
  let at = pixel_value_at(id);
  let colour = print_pixel_then_its_finish_colour_stage(
    vec3f(transmittance[at], transmittance[at + 1u], transmittance[at + 2u]));
  printed[at] = colour.x;
  printed[at + 1u] = colour.y;
  printed[at + 2u] = colour.z;
}

@compute @workgroup_size(${DEVELOP_GROUP})
fn sum_thumb_columns(@builtin(global_invocation_id) id: vec3u) {
  if (id.x >= frame.thumb_width || id.y >= frame.row_count) { return; }
  let first = u32(tables[frame.first_column_at + id.x]);
  let end = u32(tables[frame.first_column_at + id.x + 1u]);
  var sum = vec3f(0.0);
  for (var column = first; column < end; column++) {
    let at = (id.y * frame.width + column) * 3u;
    sum += vec3f(printed[at], printed[at + 1u], printed[at + 2u]);
  }
  let out = (id.y * frame.thumb_width + id.x) * 3u;
  thumb_sums[out] = sum.x;
  thumb_sums[out + 1u] = sum.y;
  thumb_sums[out + 2u] = sum.z;
}

@compute @workgroup_size(${DEVELOP_GROUP})
fn output_pixels(@builtin(global_invocation_id) id: vec3u) {
  if (id.x >= frame.width || id.y >= frame.row_count) { return; }
  let at = pixel_value_at(id);
  let encoded = apply_output_to_pixel(vec3f(printed[at], printed[at + 1u], printed[at + 2u]));
  printed[at] = encoded.x;
  printed[at + 1u] = encoded.y;
  printed[at + 2u] = encoded.z;
}

@compute @workgroup_size(${DEVELOP_GROUP})
fn quantise_four_bytes_a_word_repeating_the_band_bottom_row(
    @builtin(global_invocation_id) id: vec3u) {
  let word = id.y * frame.words_across + id.x;
  if (word * 4u >= frame.band_bytes) { return; }
  let row_values = frame.width * 3u;
  var packed = 0u;
  for (var k = 0u; k < 4u; k++) {
    let byte = word * 4u + k;
    if (byte >= frame.band_bytes) { break; }
    let row = min(byte / row_values, frame.row_count - 1u);
    let in_row = byte % row_values;
    let sample = (frame.first_row + row) * row_values + in_row;
    let quantised = quantise_sample_with_tpdf_dither_by_sample_number(
      printed[row * row_values + in_row], sample);
    packed |= quantised << (8u * k);
  }
  rgb8[word] = packed;
}
`;

  function pushScopesSinceARefusedStepThrowsNothing(device) {
    device.pushErrorScope("out-of-memory");
    device.pushErrorScope("validation");
  }

  async function openDevice() {
    if (!self.navigator || !navigator.gpu) {
      return { error: "this browser has no WebGPU", hasNoWebGpu: true };
    }
    const adapter = await navigator.gpu.requestAdapter({
      powerPreference: "high-performance" });
    if (!adapter) {
      return { error: "no graphics card found", hasNoAdapter: true,
               detail: "requestAdapter(high-performance) returned null" };
    }
    const info = adapter.info || {};
    const limits = adapter.limits;
    const device = await adapter.requestDevice({ requiredLimits: {
      maxStorageBufferBindingSize: limits.maxStorageBufferBindingSize,
      maxBufferSize: limits.maxBufferSize,
    } });
    try {
      return await compilePipelinesOn(device, adapter, info);
    } catch (e) {
      device.destroy();
      throw e;
    }
  }

  async function compilePipelinesOn(device, adapter, info) {
    const module = device.createShaderModule({ code: SHADER });
    const errors = (await module.getCompilationInfo()).messages
      .filter(message => message.type === "error");
    if (errors.length > 0) {
      device.destroy();
      return { error: "dust removal and noise reduction do not run on this graphics card",
               detail: "shader compile: " + errors[0].lineNum + ":" + errors[0].linePos + " " + errors[0].message };
    }
    const jpegModule = device.createShaderModule({ code: JPEG_SHADER });
    const jpegErrors = (await jpegModule.getCompilationInfo()).messages
      .filter(message => message.type === "error");
    if (jpegErrors.length > 0) {
      device.destroy();
      return { error: "dust removal and noise reduction do not run on this graphics card",
               detail: "jpeg shader compile: " + jpegErrors[0].lineNum + ":" + jpegErrors[0].linePos + " " +
                 jpegErrors[0].message };
    }
    const developModule = device.createShaderModule({ code: DEVELOP_SHADER });
    const developErrors = (await developModule.getCompilationInfo()).messages
      .filter(message => message.type === "error");
    if (developErrors.length > 0) {
      device.destroy();
      return { error: "developing does not run on this graphics card",
               detail: "develop shader compile: " + developErrors[0].lineNum + ":" + developErrors[0].linePos + " " +
                 developErrors[0].message };
    }
    const step = (entry, bindingsInAutoLayout, fromModule = module) => ({
      pipeline: device.createComputePipeline({
        layout: "auto", compute: { module: fromModule, entryPoint: entry } }),
      bindingsInAutoLayout,
    });
    const gpu = {
      device,
      split: step("split_rgb_into_stabilised_opponent_planes", [0, 1, 2, 3, 4]),
      join: step("join_opponent_planes_into_unstabilised_rgb", [0, 1, 2, 3, 4]),
      beginShrink: step("begin_shrink_with_the_plane_as_c0_and_a_zero_total", [0, 5, 6, 9]),
      smoothVertical: step("smooth_vertical", [0, 6, 7]),
      smoothHorizontal: step("smooth_horizontal_then_add_the_shrunk_detail", [0, 6, 7, 8, 9]),
      finishShrink: step("finish_shrink_adding_the_last_smooth_plane", [0, 5, 6, 9]),
      quantiseJpegBlocks: step("quantise_blocks", [0, 1, 2, 3], jpegModule),
      printPixels: step("print_pixels", [0, 1, 2, 3], developModule),
      sumThumbColumns: step("sum_thumb_columns", [0, 1, 3, 4], developModule),
      outputPixels: step("output_pixels", [0, 1, 3], developModule),
      quantiseBytes: step("quantise_four_bytes_a_word_repeating_the_band_bottom_row",
                          [0, 3, 5], developModule),
      developments: new Map(),
      nextDevelopment: 1,
      adapterName: [info.vendor, info.architecture, info.device, info.description]
        .filter(Boolean).join(" ") || "an adapter without a name",
      isFallbackAdapter: Boolean(info.isFallbackAdapter || adapter.isFallbackAdapter),
      networks: null,
      nextNetworkObject: 1,
      lostReason: null,
      reopenings: 0,
    };
    return { gpu };
  }

  function markLostIfStillTheDeviceInUse(gpu, device) {
    device.lost.then(info => {
      if (gpu.device === device) gpu.lostReason = info.message || info.reason;
    });
  }

  async function open() {
    const opened = await openDevice();
    if (opened.gpu) markLostIfStillTheDeviceInUse(opened.gpu, opened.gpu.device);
    return opened;
  }

  async function reopenIfLost(gpu) {
    if (gpu.lostReason === null) return;
    let reopened;
    try {
      reopened = await openDevice();
    } catch (e) {
      reopened = { error: "WebGPU: " + (e && e.message || e) };
    }
    if (!reopened.gpu) {
      throw gpuError(GPU_STOPPED, "device lost: " + gpu.lostReason + "; reopening: " +
                     (reopened.detail || reopened.error));
    }
    if (isSoftwareAdapter(reopened.gpu)) {
      reopened.gpu.device.destroy();
      throw gpuError(GPU_STOPPED, "device lost: " + gpu.lostReason + "; reopened on a software adapter: " +
                     reopened.gpu.adapterName);
    }
    const replacedDevice = gpu.device;
    Object.assign(gpu, reopened.gpu, {
      nextDevelopment: gpu.nextDevelopment,
      nextNetworkObject: gpu.nextNetworkObject,
      reopenings: gpu.reopenings + 1,
    });
    markLostIfStillTheDeviceInUse(gpu, gpu.device);
    replacedDevice.destroy();
  }

  function markLostAndStop(gpu, device, why) {
    if (gpu.device === device && gpu.lostReason === null) gpu.lostReason = why;
    return gpuError(GPU_STOPPED, why);
  }

  async function mapForReadingOrStop(gpu, device, readback, bytes, what) {
    try {
      await readback.mapAsync(GPUMapMode.READ, 0, bytes);
    } catch (e) {
      throw markLostAndStop(gpu, device, what + " readback: " + (e && e.message || e));
    }
  }

  function readQxGpuNoise(memory, qxGpuNoiseByteOffset) {
    const view = new DataView(memory.buffer, qxGpuNoiseByteOffset);
    const floats = at => Array.from({ length: 3 }, (_, i) =>
      view.getFloat32(at + 4 * i, true));
    const thresholds = Array.from({ length: 3 }, (_, plane) =>
      Array.from({ length: SCALES }, (_, scale) =>
        view.getFloat32(24 + 4 * (plane * SCALES + scale), true)));
    return { slope: floats(0), offset: floats(12), thresholds };
  }

  function getBandRowsThatFitMemoryAndOneBinding(gpu, width) {
    const limits = gpu.device.limits;
    const bindingBytes = Math.min(limits.maxStorageBufferBindingSize,
                                  limits.maxBufferSize);
    const rowBytes = width * 4;
    const rows = Math.min(Math.floor(BAND_GPU_MEMORY_BYTES_MOST / (PLANES_PER_BAND * rowBytes)),
                          Math.floor(bindingBytes / (3 * rowBytes)));
    return rows - 2 * HALO_ROWS;
  }

  function makePassUniform(device, width, rows, settings, spacing, threshold) {
    const bytes = new ArrayBuffer(48);
    const view = new DataView(bytes);
    view.setUint32(0, width, true);
    view.setUint32(4, rows, true);
    view.setInt32(8, spacing, true);
    view.setFloat32(12, threshold, true);
    for (let channel = 0; channel < 3; channel++) {
      view.setFloat32(16 + 4 * channel, settings.slope[channel], true);
      view.setFloat32(32 + 4 * channel, settings.offset[channel], true);
    }
    const buffer = device.createBuffer({
      size: 48, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST });
    device.queue.writeBuffer(buffer, 0, bytes);
    return buffer;
  }

  async function reduceNoise(gpu, memory, rgbPixelsByteOffset, width, height,
                             qxGpuNoiseByteOffset, bandRowsOrZeroForAsManyAsFit) {
    await reopenIfLost(gpu);
    const device = gpu.device;
    const settings = readQxGpuNoise(memory, qxGpuNoiseByteOffset);
    const band = bandRowsOrZeroForAsManyAsFit
      ? Math.max(bandRowsOrZeroForAsManyAsFit, BAND_ROWS_LEAST_SO_KEPT_ROWS_ARE_UNWRITTEN)
      : getBandRowsThatFitMemoryAndOneBinding(gpu, width);
    if (band < BAND_ROWS_LEAST_SO_KEPT_ROWS_ARE_UNWRITTEN) {
      throw gpuError("this frame is too large for this graphics card",
                     "noise: " + width + " px wide leaves " + band + " band rows, needs " +
                     BAND_ROWS_LEAST_SO_KEPT_ROWS_ARE_UNWRITTEN);
    }
    const rowBytes = width * 4;
    const regionRowsMost = Math.min(height, band + 2 * HALO_ROWS);
    const storage = GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST |
                    GPUBufferUsage.COPY_SRC;
    const made = [];
    const makeBuffer = (bytes, usage) => {
      const buffer = device.createBuffer({ size: bytes, usage });
      made.push(buffer);
      return buffer;
    };
    const makePlane = () => makeBuffer(regionRowsMost * rowBytes, storage);
    const rgb = makeBuffer(3 * regionRowsMost * rowBytes, storage);
    const opponent = [makePlane(), makePlane(), makePlane()];
    const coarses = [makePlane(), makePlane()];
    const verticalSum = makePlane();
    const total = makePlane();
    const readback = makeBuffer(3 * Math.min(height, band) * rowBytes,
                                GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
    let nextBandHaloInputRows = null;
    try {
      for (let start = 0; start < height; start += band) {
        const end = Math.min(height, start + band);
        const regionStart = Math.max(0, start - HALO_ROWS);
        const regionEnd = Math.min(height, end + HALO_ROWS);
        const regionRows = regionEnd - regionStart;
        let at = 0;
        if (nextBandHaloInputRows !== null) {
          device.queue.writeBuffer(rgb, 0, nextBandHaloInputRows);
          at = nextBandHaloInputRows.byteLength;
        }
        const firstFromMemory = nextBandHaloInputRows !== null ? start : regionStart;
        device.queue.writeBuffer(rgb, at, new Float32Array(
          memory.buffer, rgbPixelsByteOffset + 3 * firstFromMemory * rowBytes,
          3 * (regionEnd - firstFromMemory) * width));
        if (end < height) {
          const keepStart = Math.max(0, end - HALO_ROWS);
          nextBandHaloInputRows = new Float32Array(memory.buffer,
                                                   rgbPixelsByteOffset + 3 * keepStart * rowBytes,
                                                   3 * (end - keepStart) * width).slice();
        }
        pushScopesSinceARefusedStepThrowsNothing(device);
        const uniforms = [];
        const uniform = (spacing, threshold) => {
          const buffer = makePassUniform(device, width, regionRows, settings,
                                         spacing, threshold);
          uniforms.push(buffer);
          return buffer;
        };
        const encoder = device.createCommandEncoder();
        const compute = encoder.beginComputePass();
        const groupsX = Math.ceil(width / GROUP_SIDE);
        const groupsY = Math.ceil(regionRows / GROUP_SIDE);
        const runStepOverRegion = (step, buffersByBindingNullIfUnused) => {
          compute.setPipeline(step.pipeline);
          compute.setBindGroup(0, device.createBindGroup({
            layout: step.pipeline.getBindGroupLayout(0),
            entries: step.bindingsInAutoLayout.map(binding => ({
              binding, resource: { buffer: buffersByBindingNullIfUnused[binding] } })),
          }));
          compute.dispatchWorkgroups(groupsX, groupsY);
        };
        const plain = uniform(0, 0);
        runStepOverRegion(gpu.split, [plain, rgb, ...opponent]);
        for (let p = 0; p < 3; p++) {
          const shrinkBuffers = (pass, coarse, smoothed) =>
            [pass, null, null, null, null, opponent[p], coarse, verticalSum,
             smoothed, total];
          runStepOverRegion(gpu.beginShrink, shrinkBuffers(plain, coarses[0], coarses[1]));
          for (let scale = 0; scale < SCALES; scale++) {
            const buffers = shrinkBuffers(uniform(1 << scale,
                                                  settings.thresholds[p][scale]),
                                          coarses[scale % 2],
                                          coarses[(scale + 1) % 2]);
            runStepOverRegion(gpu.smoothVertical, buffers);
            runStepOverRegion(gpu.smoothHorizontal, buffers);
          }
          runStepOverRegion(gpu.finishShrink, shrinkBuffers(plain, coarses[SCALES % 2],
                                              coarses[(SCALES + 1) % 2]));
        }
        runStepOverRegion(gpu.join, [plain, rgb, ...opponent]);
        compute.end();
        const bandBytes = 3 * (end - start) * rowBytes;
        encoder.copyBufferToBuffer(rgb, 3 * (start - regionStart) * rowBytes,
                                   readback, 0, bandBytes);
        device.queue.submit([encoder.finish()]);
        for (const scope of ["validation", "out-of-memory"]) {
          const error = await device.popErrorScope();
          if (error) throw gpuError(GPU_STOPPED, "noise " + scope + ": " + error.message);
        }
        await mapForReadingOrStop(gpu, device, readback, bandBytes, "noise");
        const heapViewMadeAfterTheAwait =
          new Float32Array(memory.buffer, rgbPixelsByteOffset + 3 * start * rowBytes,
                           3 * (end - start) * width);
        heapViewMadeAfterTheAwait.set(new Float32Array(readback.getMappedRange(0, bandBytes)));
        readback.unmap();
        uniforms.forEach(buffer => buffer.destroy());
      }
    } finally {
      made.forEach(buffer => buffer.destroy());
    }
  }

  async function quantiseJpegBlocks(gpu, memory, rgbRowsByteOffset, width,
                                    blockRows, tablesByteOffset,
                                    coefficientsByteOffset) {
    await reopenIfLost(gpu);
    const device = gpu.device;
    const blocksAcross = Math.ceil(width / 8);
    const blockCount = blocksAcross * blockRows;
    const rgbBytes = blockRows * 8 * width * 3;
    const rgbBytesPaddedToWords = Math.ceil(rgbBytes / 4) * 4;
    const coefficientBytes = blockCount * 3 * 64 * 2;
    const storage = GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST;
    const made = [];
    const makeBuffer = (bytes, usage) => {
      const buffer = device.createBuffer({ size: bytes, usage });
      made.push(buffer);
      return buffer;
    };
    try {
      const uniform = makeBuffer(16, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST);
      device.queue.writeBuffer(uniform, 0, new Uint32Array([width, blocksAcross, blockCount, 0]));
      const rgb = makeBuffer(rgbBytesPaddedToWords, storage);
      const rows = new Uint8Array(rgbBytesPaddedToWords);
      rows.set(new Uint8Array(memory.buffer, rgbRowsByteOffset, rgbBytes));
      device.queue.writeBuffer(rgb, 0, rows);
      const tables = makeBuffer(JPEG_TABLES_BYTES, storage);
      device.queue.writeBuffer(tables, 0,
                               new Uint8Array(memory.buffer, tablesByteOffset, JPEG_TABLES_BYTES));
      const coefficients = makeBuffer(coefficientBytes,
                                      GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC);
      const readback = makeBuffer(coefficientBytes,
                                  GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST);
      pushScopesSinceARefusedStepThrowsNothing(device);
      const encoder = device.createCommandEncoder();
      const compute = encoder.beginComputePass();
      const step = gpu.quantiseJpegBlocks;
      const buffers = [uniform, rgb, tables, coefficients];
      compute.setPipeline(step.pipeline);
      compute.setBindGroup(0, device.createBindGroup({
        layout: step.pipeline.getBindGroupLayout(0),
        entries: step.bindingsInAutoLayout.map(binding => ({
          binding, resource: { buffer: buffers[binding] } })),
      }));
      compute.dispatchWorkgroups(Math.ceil(blockCount * 3 / JPEG_GROUP));
      compute.end();
      encoder.copyBufferToBuffer(coefficients, 0, readback, 0, coefficientBytes);
      device.queue.submit([encoder.finish()]);
      for (const scope of ["validation", "out-of-memory"]) {
        const error = await device.popErrorScope();
        if (error) throw gpuError(GPU_STOPPED, "jpeg " + scope + ": " + error.message);
      }
      await mapForReadingOrStop(gpu, device, readback, coefficientBytes, "jpeg");
      const heapViewMadeAfterTheAwait =
        new Uint8Array(memory.buffer, coefficientsByteOffset, coefficientBytes);
      heapViewMadeAfterTheAwait.set(new Uint8Array(readback.getMappedRange(0, coefficientBytes)));
      readback.unmap();
    } finally {
      made.forEach(buffer => buffer.destroy());
    }
  }

  const QX_GPU_DEVELOP_FRAME_OFFSETS_QX_GPU_C_STATIC_ASSERTS = {
    width: 0, height: 4, thumbWidth: 8, isBlackAndWhite: 12, isClipOnly: 16,
    bwLuminanceWeights: 20, scannerToRec2020: 32, linearRec2020ToLinearTarget: 68,
    targetLinearToXyz: 104, xyzToTargetLinear: 140, filmToLinear: 176, cubeNodes: 180,
    targetMaxChroma: 184, rec2020MaxChroma: 188, curveBySqrtValue: 192,
    thumbColumnOfColumn: 196, jpegTables: 200, bytes: 204 };
  const DEVELOP_UNIFORM_ROW_COUNT_AT = 4;
  const DEVELOP_UNIFORM_BAND_BYTES_AT = 28;
  const DEVELOP_UNIFORM_WORDS_ACROSS_AT = 56;

  function throwIfLost(gpu) {
    if (gpu.lostReason !== null) throw gpuError(GPU_STOPPED, "device lost: " + gpu.lostReason);
  }

  async function popScopes(device, what) {
    for (const scope of ["validation", "out-of-memory"]) {
      const error = await device.popErrorScope();
      if (error) throw gpuError(GPU_STOPPED, what + " " + scope + ": " + error.message);
    }
  }

  function makeDevelopFrameUniform(view, tablesAt) {
    const F = QX_GPU_DEVELOP_FRAME_OFFSETS_QX_GPU_C_STATIC_ASSERTS;
    const bytes = new ArrayBuffer(DEVELOP_FRAME_UNIFORM_BYTES);
    const uniform = new DataView(bytes);
    const u32 = at => view.getUint32(at, true);
    [u32(F.width), 0, 0, u32(F.thumbWidth), u32(F.cubeNodes) !== 0 ? 1 : 0, u32(F.isBlackAndWhite),
     u32(F.isClipOnly), 0, tablesAt.film, tablesAt.cube, tablesAt.targetChroma, tablesAt.rec2020Chroma,
     tablesAt.curve, tablesAt.firstColumn, 0, 0].forEach((value, i) => uniform.setUint32(4 * i, value, true));
    for (let k = 0; k < 3; k++) {
      uniform.setFloat32(64 + 4 * k, view.getFloat32(F.bwLuminanceWeights + 4 * k, true), true);
    }
    [F.scannerToRec2020, F.linearRec2020ToLinearTarget, F.targetLinearToXyz, F.xyzToTargetLinear]
      .forEach((matrixAt, m) => {
        for (let row = 0; row < 3; row++) {
          for (let column = 0; column < 3; column++) {
            uniform.setFloat32(80 + 48 * m + 16 * row + 4 * column,
                               view.getFloat32(matrixAt + 4 * (3 * row + column), true), true);
          }
        }
      });
    return bytes;
  }

  function firstFrameColumnOfEachThumbColumnThenTheWidth(thumbColumnOfColumnRunningLeftToRight, thumbWidth) {
    const width = thumbColumnOfColumnRunningLeftToRight.length;
    const firstColumns = new Float32Array(thumbWidth + 1);
    let thumbColumn = 0;
    for (let column = 0; column < width; column++) {
      while (thumbColumn <= thumbColumnOfColumnRunningLeftToRight[column]) firstColumns[thumbColumn++] = column;
    }
    while (thumbColumn <= thumbWidth) firstColumns[thumbColumn++] = width;
    return firstColumns;
  }

  async function openDevelop(gpu, memory, qxGpuDevelopFrameByteOffset) {
    await reopenIfLost(gpu);
    const F = QX_GPU_DEVELOP_FRAME_OFFSETS_QX_GPU_C_STATIC_ASSERTS;
    const device = gpu.device;
    const view = new DataView(memory.buffer, qxGpuDevelopFrameByteOffset, F.bytes);
    const u32 = at => view.getUint32(at, true);
    const width = u32(F.width), thumbWidth = u32(F.thumbWidth);
    const hasCube = u32(F.cubeNodes) !== 0;
    const tablesAt = {};
    let values = 0;
    for (const [name, count] of [["film", FILM_TO_LINEAR_VALUES], ["cube", hasCube ? CUBE_VALUES : 0],
                                 ["targetChroma", MAX_CHROMA_VALUES], ["rec2020Chroma", MAX_CHROMA_VALUES],
                                 ["curve", OUTPUT_CURVE_VALUES], ["firstColumn", thumbWidth ? thumbWidth + 1 : 0]]) {
      tablesAt[name] = values;
      values += count;
    }
    const frameTablesUploadedOnceForEveryBand = new Float32Array(values);
    const floats = (pointer, count) => new Float32Array(memory.buffer, pointer, count);
    frameTablesUploadedOnceForEveryBand.set(floats(u32(F.filmToLinear), FILM_TO_LINEAR_VALUES), tablesAt.film);
    if (hasCube) frameTablesUploadedOnceForEveryBand.set(floats(u32(F.cubeNodes), CUBE_VALUES), tablesAt.cube);
    frameTablesUploadedOnceForEveryBand.set(floats(u32(F.targetMaxChroma), MAX_CHROMA_VALUES), tablesAt.targetChroma);
    frameTablesUploadedOnceForEveryBand.set(floats(u32(F.rec2020MaxChroma), MAX_CHROMA_VALUES), tablesAt.rec2020Chroma);
    frameTablesUploadedOnceForEveryBand.set(floats(u32(F.curveBySqrtValue), OUTPUT_CURVE_VALUES), tablesAt.curve);
    if (thumbWidth) {
      const mapQxDevelopOpenChecked = new Uint32Array(memory.buffer, u32(F.thumbColumnOfColumn), width);
      frameTablesUploadedOnceForEveryBand.set(
        firstFrameColumnOfEachThumbColumnThenTheWidth(mapQxDevelopOpenChecked, thumbWidth), tablesAt.firstColumn);
    }
    const jpegTables = new Uint8Array(memory.buffer, u32(F.jpegTables), JPEG_TABLES_BYTES).slice();
    const frameUniform = makeDevelopFrameUniform(view, tablesAt);
    const blocksAcross = Math.ceil(width / 8);
    const bandValues = DEVELOP_BAND_ROWS * width * 3;
    const coefficientBytesMost = blocksAcross * (DEVELOP_BAND_ROWS / 8) * 3 * 64 * 2;
    const thumbBytesMost = DEVELOP_BAND_ROWS * thumbWidth * 3 * 4;
    const storage = GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_DST;
    const made = [];
    const makeBuffer = (bytes, usage) => {
      const buffer = device.createBuffer({ size: Math.max(4, bytes), usage });
      made.push(buffer);
      return buffer;
    };
    pushScopesSinceARefusedStepThrowsNothing(device);
    const d = {
      width, thumbWidth, blocksAcross, frameUniform, made, readbackWithRgb8: null,
      uniform: makeBuffer(DEVELOP_FRAME_UNIFORM_BYTES, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST),
      jpegUniform: makeBuffer(16, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST),
      tables: makeBuffer(frameTablesUploadedOnceForEveryBand.byteLength, storage),
      jpegTables: makeBuffer(JPEG_TABLES_BYTES, storage),
      transmittance: makeBuffer(bandValues * 4, storage),
      printed: makeBuffer(bandValues * 4, GPUBufferUsage.STORAGE),
      thumbSums: makeBuffer(thumbBytesMost, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC),
      rgb8: makeBuffer(Math.ceil(bandValues / 4) * 4, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC),
      coefficients: makeBuffer(coefficientBytesMost, GPUBufferUsage.STORAGE | GPUBufferUsage.COPY_SRC),
      readback: makeBuffer(coefficientBytesMost + thumbBytesMost,
                           GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST),
    };
    try {
      device.queue.writeBuffer(d.tables, 0, frameTablesUploadedOnceForEveryBand);
      device.queue.writeBuffer(d.jpegTables, 0, jpegTables);
      const buffers = [d.uniform, d.tables, d.transmittance, d.printed, d.thumbSums, d.rgb8];
      const bind = (step, buffersByBinding) => device.createBindGroup({
        layout: step.pipeline.getBindGroupLayout(0),
        entries: step.bindingsInAutoLayout.map(binding => ({
          binding, resource: { buffer: buffersByBinding[binding] } })),
      });
      d.groups = {
        print: bind(gpu.printPixels, buffers),
        sum: bind(gpu.sumThumbColumns, buffers),
        output: bind(gpu.outputPixels, buffers),
        bytes: bind(gpu.quantiseBytes, buffers),
        blocks: bind(gpu.quantiseJpegBlocks, [d.jpegUniform, d.rgb8, d.jpegTables, d.coefficients]),
      };
      await popScopes(device, "develop open");
    } catch (e) {
      made.forEach(buffer => buffer.destroy());
      throw e;
    }
    const develop = gpu.nextDevelopment++;
    gpu.developments.set(develop, d);
    return develop;
  }

  async function developBandInOnePassOneSubmitOneReadbackReadingRgb8OrNot(gpu, memory, develop, rowsByteOffset, rowCount, firstRow,
                                            coefficientsByteOffset, thumbSumsByteOffset,
                                            rgb8ByteOffsetOrNull) {
    throwIfLost(gpu);
    const d = gpu.developments.get(develop);
    if (!d) throw gpuError(GPU_STOPPED, "develop " + develop + " is not open");
    const device = gpu.device;
    const width = d.width;
    const blockRows = Math.ceil(rowCount / 8);
    const bandBytes = blockRows * 8 * width * 3;
    const words = Math.ceil(bandBytes / 4);
    const wordGroups = Math.ceil(words / DEVELOP_GROUP);
    const wordGroupsAcross = Math.min(wordGroups, DEVELOP_DISPATCH_GROUPS_MOST);
    const blockCount = d.blocksAcross * blockRows;
    const coefficientBytes = blockCount * 3 * 64 * 2;
    const thumbBytes = rowCount * d.thumbWidth * 3 * 4;
    const rgb8Bytes = rgb8ByteOffsetOrNull === null ? 0 : words * 4;
    if (rgb8Bytes && !d.readbackWithRgb8) {
      d.readbackWithRgb8 = device.createBuffer({ size: d.readback.size + d.rgb8.size,
                                                 usage: GPUBufferUsage.MAP_READ | GPUBufferUsage.COPY_DST });
      d.made.push(d.readbackWithRgb8);
    }
    const readback = rgb8Bytes ? d.readbackWithRgb8 : d.readback;
    const uniform = new DataView(d.frameUniform);
    uniform.setUint32(DEVELOP_UNIFORM_ROW_COUNT_AT, rowCount, true);
    uniform.setUint32(DEVELOP_UNIFORM_ROW_COUNT_AT + 4, firstRow, true);
    uniform.setUint32(DEVELOP_UNIFORM_BAND_BYTES_AT, bandBytes, true);
    uniform.setUint32(DEVELOP_UNIFORM_WORDS_ACROSS_AT, wordGroupsAcross * DEVELOP_GROUP, true);
    device.queue.writeBuffer(d.uniform, 0, d.frameUniform);
    device.queue.writeBuffer(d.jpegUniform, 0, new Uint32Array([width, d.blocksAcross, blockCount, 0]));
    device.queue.writeBuffer(d.transmittance, 0, memory.buffer, rowsByteOffset, rowCount * width * 3 * 4);
    pushScopesSinceARefusedStepThrowsNothing(device);
    const encoder = device.createCommandEncoder();
    const compute = encoder.beginComputePass();
    const run = (step, group, x, y) => {
      compute.setPipeline(step.pipeline);
      compute.setBindGroup(0, group);
      compute.dispatchWorkgroups(x, y);
    };
    const pixelGroups = Math.ceil(width / DEVELOP_GROUP);
    run(gpu.printPixels, d.groups.print, pixelGroups, rowCount);
    if (d.thumbWidth) run(gpu.sumThumbColumns, d.groups.sum, Math.ceil(d.thumbWidth / DEVELOP_GROUP), rowCount);
    run(gpu.outputPixels, d.groups.output, pixelGroups, rowCount);
    run(gpu.quantiseBytes, d.groups.bytes, wordGroupsAcross, Math.ceil(wordGroups / wordGroupsAcross));
    run(gpu.quantiseJpegBlocks, d.groups.blocks, Math.ceil(blockCount * 3 / JPEG_GROUP), 1);
    compute.end();
    encoder.copyBufferToBuffer(d.coefficients, 0, readback, 0, coefficientBytes);
    if (thumbBytes) encoder.copyBufferToBuffer(d.thumbSums, 0, readback, coefficientBytes, thumbBytes);
    if (rgb8Bytes) encoder.copyBufferToBuffer(d.rgb8, 0, readback, coefficientBytes + thumbBytes, rgb8Bytes);
    device.queue.submit([encoder.finish()]);
    await popScopes(device, "develop");
    const readBytes = coefficientBytes + thumbBytes + rgb8Bytes;
    await mapForReadingOrStop(gpu, device, readback, readBytes, "develop");
    try {
      const mapped = readback.getMappedRange(0, readBytes);
      const intoHeapMadeAfterTheAwait = (byteOffset, from, length) =>
        new Uint8Array(memory.buffer, byteOffset, length).set(new Uint8Array(mapped, from, length));
      intoHeapMadeAfterTheAwait(coefficientsByteOffset, 0, coefficientBytes);
      if (thumbBytes) intoHeapMadeAfterTheAwait(thumbSumsByteOffset, coefficientBytes, thumbBytes);
      if (rgb8Bytes) intoHeapMadeAfterTheAwait(rgb8ByteOffsetOrNull, coefficientBytes + thumbBytes, bandBytes);
    } finally {
      readback.unmap();
    }
  }

  const developBand = (gpu, memory, develop, rows, rowCount, firstRow, coefficients, thumbSums) =>
    developBandInOnePassOneSubmitOneReadbackReadingRgb8OrNot(gpu, memory, develop, rows, rowCount, firstRow, coefficients, thumbSums, null);

  const developBandAlsoReadingTheWholeBlockRgb8ItFedTheDct = (gpu, memory, develop, rows, rowCount, firstRow, coefficients, thumbSums, rgb8) =>
    developBandInOnePassOneSubmitOneReadbackReadingRgb8OrNot(gpu, memory, develop, rows, rowCount, firstRow, coefficients, thumbSums, rgb8);

  function closeDevelop(gpu, develop) {
    const d = gpu.developments.get(develop);
    if (!d) return;
    gpu.developments.delete(develop);
    d.made.forEach(buffer => buffer.destroy());
  }

  const CPU_ADAPTER_NAMES = /swiftshader|llvmpipe|lavapipe|softpipe|software|basic render/i;
  const NO_GPU_OBJECT = 0;
  const READ = 0;
  const SHARED_WGSL = "common";

  const isSoftwareAdapter = gpu => gpu.isFallbackAdapter || CPU_ADAPTER_NAMES.test(gpu.adapterName);

  function refusalOf(opened) {
    const gpu = opened.gpu;
    if (!gpu) return { hasNoWebGpu: Boolean(opened.hasNoWebGpu), hasNoAdapter: Boolean(opened.hasNoAdapter),
                       error: opened.error, detail: opened.detail || opened.error };
    if (isSoftwareAdapter(gpu)) return { isSoftware: true, detail: "software adapter: " + gpu.adapterName };
    return null;
  }

  async function openNetwork(opened, network, wgslByPipelineName) {
    const gpu = opened.gpu;
    if (!gpu.networks) {
      gpu.networks = { device: gpu.device, pipelines: {}, opened: new Set(), objects: new Map(),
                       encoder: null, pass: null };
    }
    const n = gpu.networks;
    if (n.opened.has(network)) return gpu.adapterName;
    const names = Object.keys(wgslByPipelineName).filter(name => name !== SHARED_WGSL);
    await Promise.all(names.map(async name => {
      const module = gpu.device.createShaderModule({
        code: (wgslByPipelineName[SHARED_WGSL] || "") + wgslByPipelineName[name] });
      n.pipelines[network + "/" + name] = await gpu.device.createComputePipelineAsync({
        layout: "auto", compute: { module, entryPoint: "main" } });
    }));
    n.opened.add(network);
    return gpu.adapterName;
  }

  function networkImports(gpuOrUndefined, memory) {
    const opened = () => {
      if (!gpuOrUndefined || !gpuOrUndefined.networks) throw gpuError(GPU_STOPPED, "no network open");
      return gpuOrUndefined.networks;
    };
    const objectOf = (d, id) => {
      const object = d.objects.get(id);
      if (object === undefined) throw gpuError(GPU_STOPPED, "network object " + id + " is gone");
      return object;
    };
    const keep = (d, object) => {
      const id = gpuOrUndefined.nextNetworkObject++;
      d.objects.set(id, object);
      return id;
    };
    const endPass = d => {
      if (d.pass) d.pass.end();
      d.pass = null;
    };
    const encoderOf = d => d.encoder || (d.encoder = d.device.createCommandEncoder());
    const suspending = f => (typeof WebAssembly.Suspending === "function" ? new WebAssembly.Suspending(f) : f);
    return {
      net_buffer(sizeBytes, usage) {
        const d = opened();
        if (gpuOrUndefined.lostReason !== null) throw gpuError(GPU_STOPPED, "device lost: " + gpuOrUndefined.lostReason);
        try {
          return keep(d, d.device.createBuffer({ size: sizeBytes, usage }));
        } catch {
          return NO_GPU_OBJECT;
        }
      },
      net_write(buffer, offsetBytes, bytes, lengthBytes) {
        const d = opened();
        d.device.queue.writeBuffer(objectOf(d, buffer), offsetBytes, memory().buffer, bytes, lengthBytes);
      },
      net_bind(pipelineName, uniformBuffer, uniformOffsetBytes, uniformLengthBytes, storageBuffers, count) {
        const d = opened(), heap = new Uint8Array(memory().buffer);
        let end = pipelineName;
        while (heap[end]) end++;
        const name = new TextDecoder().decode(heap.subarray(pipelineName, end)), pipeline = d.pipelines[name];
        if (!pipeline) throw gpuError(GPU_STOPPED, "network pipeline " + name + " is not open");
        const entries = [{ binding: 0, resource: { buffer: objectOf(d, uniformBuffer),
                                                   offset: uniformOffsetBytes, size: uniformLengthBytes } }];
        new Uint32Array(memory().buffer, storageBuffers, count).forEach((id, i) =>
          entries.push({ binding: i + 1, resource: { buffer: objectOf(d, id) } }));
        return keep(d, { pipeline,
                         group: d.device.createBindGroup({ layout: pipeline.getBindGroupLayout(0), entries }) });
      },
      net_dispatch(bindGroup, x, y, z) {
        const d = opened(), bound = objectOf(d, bindGroup);
        if (!d.pass) d.pass = encoderOf(d).beginComputePass();
        d.pass.setPipeline(bound.pipeline);
        d.pass.setBindGroup(0, bound.group);
        d.pass.dispatchWorkgroups(x, y, z);
      },
      net_copy(from, fromOffsetBytes, to, toOffsetBytes, lengthBytes) {
        const d = opened();
        endPass(d);
        encoderOf(d).copyBufferToBuffer(objectOf(d, from), fromOffsetBytes, objectOf(d, to), toOffsetBytes,
                                        lengthBytes);
      },
      net_submit() {
        const d = opened();
        endPass(d);
        if (d.encoder) d.device.queue.submit([d.encoder.finish()]);
        d.encoder = null;
      },
      net_read: suspending(async (buffer, lengthBytes, into) => {
        const d = opened(), read = objectOf(d, buffer);
        await mapForReadingOrStop(gpuOrUndefined, d.device, read, lengthBytes, "network");
        new Uint8Array(memory().buffer, into, lengthBytes).set(new Uint8Array(read.getMappedRange(0, lengthBytes)));
        read.unmap();
        return READ;
      }),
      net_release(object) {
        const d = gpuOrUndefined && gpuOrUndefined.networks;
        if (!d) return;
        const released = d.objects.get(object);
        d.objects.delete(object);
        if (released instanceof GPUBuffer) released.destroy();
      },
    };
  }

  return { open, reopenIfLost, reduceNoise, quantiseJpegBlocks, openDevelop, developBand, developBandAlsoReadingTheWholeBlockRgb8ItFedTheDct, closeDevelop,
           refusalOf, openNetwork, networkImports, isSoftwareAdapter };
})();
