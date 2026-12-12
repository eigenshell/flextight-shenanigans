// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
self.QxGpu = (() => {
  const GPU_STOPPED = "the graphics card stopped responding: reload the page";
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

// NaN and inf count as 0 (by their bits: no NaN compare to optimise away)
fn clean(value: f32) -> f32 {
  if ((bitcast<u32>(value) & 0x7f800000u) == 0x7f800000u) { return 0.0; }
  return value;
}

// the generalised Anscombe transform (ft_stabilise_variance)
fn stabilise(value: f32, channel: u32) -> f32 {
  let slope = pass_.slope[channel];
  let offset = pass_.offset[channel];
  if (slope > 0.0) {
    let inside = slope * value + 0.375 * slope * slope + offset;
    return 2.0 / slope * sqrt(max(inside, 0.0));
  }
  return value / sqrt(offset);
}

// its closed-form unbiased inverse (ft_unstabilise_variance)
fn unstabilise(z: f32, channel: u32) -> f32 {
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

// RGB -> the opponent planes, through the transform
@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn split(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let index = id.y * pass_.width + id.x;
  var values: vec3f;
  for (var channel = 0u; channel < 3u; channel++) {
    values[channel] = stabilise(clean(rgb[3u * index + channel]), channel);
  }
  luminance[index] = (values.r + values.g + values.b) * INVERSE_SQRT3;
  chroma1[index] = (values.r - values.b) * INVERSE_SQRT2;
  chroma2[index] = (values.r - 2.0 * values.g + values.b) * INVERSE_SQRT6;
}

// the opponent planes -> RGB, through the inverse
@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn join(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let index = id.y * pass_.width + id.x;
  let y = luminance[index] * INVERSE_SQRT3;
  let c1 = chroma1[index] * INVERSE_SQRT2;
  let c2 = chroma2[index] * INVERSE_SQRT6;
  let values = vec3f(y + c1 + c2, y - 2.0 * c2, y - c1 + c2);
  for (var channel = 0u; channel < 3u; channel++) {
    rgb[3u * index + channel] = unstabilise(values[channel], channel);
  }
}

// mirror without repeating the edge sample (ft_atrous.c reflect)
fn reflect(index: i32, count: i32) -> i32 {
  if (index < 0) { return -index; }
  if (index >= count) { return 2 * count - 2 - index; }
  return index;
}

fn shrink(detail: f32, threshold: f32) -> f32 {
  if (detail > threshold) { return detail - threshold; }
  if (detail < -threshold) { return detail + threshold; }
  return 0.0;
}

// c_0 = the plane; the total starts at 0
@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn begin_shrink(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let index = id.y * pass_.width + id.x;
  coarse[index] = clean(plane[index]);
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
    B3_EDGE * coarse[u32(reflect(y - 2 * s, rows)) * width + id.x] +
    B3_NEAR * coarse[u32(reflect(y - s, rows)) * width + id.x] +
    B3_MIDDLE * coarse[id.y * width + id.x] +
    B3_NEAR * coarse[u32(reflect(y + s, rows)) * width + id.x] +
    B3_EDGE * coarse[u32(reflect(y + 2 * s, rows)) * width + id.x];
}

// the horizontal smoothing (c_{j+1}), then the shrunk detail added up
@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn smooth_horizontal(@builtin(global_invocation_id) id: vec3u) {
  if (is_outside(id)) { return; }
  let width = i32(pass_.width);
  let row = id.y * pass_.width;
  let x = i32(id.x);
  let s = pass_.spacing;
  let index = row + id.x;
  let value =
    B3_EDGE * vertical_sum[row + u32(reflect(x - 2 * s, width))] +
    B3_NEAR * vertical_sum[row + u32(reflect(x - s, width))] +
    B3_MIDDLE * vertical_sum[index] +
    B3_NEAR * vertical_sum[row + u32(reflect(x + s, width))] +
    B3_EDGE * vertical_sum[row + u32(reflect(x + 2 * s, width))];
  smoothed[index] = value;
  total[index] += shrink(coarse[index] - value, pass_.threshold);
}

// the plane = the total plus the last smooth plane, c_5
@compute @workgroup_size(${GROUP_SIDE}, ${GROUP_SIDE})
fn finish_shrink(@builtin(global_invocation_id) id: vec3u) {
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

  function pushScopesSinceARefusedStepThrowsNothing(device) {
    device.pushErrorScope("out-of-memory");
    device.pushErrorScope("validation");
  }

  async function open() {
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
    const step = (entry, bindingsInAutoLayout, fromModule = module) => ({
      pipeline: device.createComputePipeline({
        layout: "auto", compute: { module: fromModule, entryPoint: entry } }),
      bindingsInAutoLayout,
    });
    const gpu = {
      device,
      split: step("split", [0, 1, 2, 3, 4]),
      join: step("join", [0, 1, 2, 3, 4]),
      beginShrink: step("begin_shrink", [0, 5, 6, 9]),
      smoothVertical: step("smooth_vertical", [0, 6, 7]),
      smoothHorizontal: step("smooth_horizontal", [0, 6, 7, 8, 9]),
      finishShrink: step("finish_shrink", [0, 5, 6, 9]),
      quantiseJpegBlocks: step("quantise_blocks", [0, 1, 2, 3], jpegModule),
      adapterName: [info.vendor, info.architecture, info.device, info.description]
        .filter(Boolean).join(" ") || "an adapter without a name",
      isFallbackAdapter: Boolean(info.isFallbackAdapter || adapter.isFallbackAdapter),
      dust: null,
      lostReason: null,
    };
    device.lost.then(info => { gpu.lostReason = info.message || info.reason; });
    return { gpu };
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
    if (gpu.lostReason !== null) {
      throw gpuError(GPU_STOPPED, "device lost: " + gpu.lostReason);
    }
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
        await readback.mapAsync(GPUMapMode.READ, 0, bandBytes);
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
    if (gpu.lostReason !== null) {
      throw gpuError(GPU_STOPPED, "device lost: " + gpu.lostReason);
    }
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
      await readback.mapAsync(GPUMapMode.READ, 0, coefficientBytes);
      const heapViewMadeAfterTheAwait =
        new Uint8Array(memory.buffer, coefficientsByteOffset, coefficientBytes);
      heapViewMadeAfterTheAwait.set(new Uint8Array(readback.getMappedRange(0, coefficientBytes)));
      readback.unmap();
    } finally {
      made.forEach(buffer => buffer.destroy());
    }
  }

  const DUST_PIPELINE_NAMES = ["prep", "blur", "conv", "pool", "head", "accept", "spots", "dilate",
                               "lifted", "out"];
  const DUST_CPU_ADAPTER_NAMES = /swiftshader|llvmpipe|lavapipe|softpipe|software|basic render/i;
  const DUST_CHROMIUM_LINUX_GPU_FLAGS = "Chromium on Linux: --enable-unsafe-webgpu " +
    "--enable-features=Vulkan --use-angle=gl-egl; chrome://gpu says what WebGPU runs on";
  const DUST_CHROMIUM_LINUX_HINT = ": on Linux, turn on WebGPU in chrome://flags";
  const DUST_NO_GPU_OBJECT = 0;
  const DUST_READ = 0;
  const DUST_READ_REFUSED = -1;

  function refuseDustWithout(opened) {
    if (opened.hasNoWebGpu) {
      return "this browser has no WebGPU, which dust removal needs: use Chrome or Edge";
    }
    if (opened.hasNoAdapter) return "dust removal found no graphics card to run on" + DUST_CHROMIUM_LINUX_HINT;
    return opened.error;
  }

  async function compileDust(device, wgslByPipelineName) {
    const pipelines = {};
    await Promise.all(DUST_PIPELINE_NAMES.map(async name => {
      const module = device.createShaderModule({ code: wgslByPipelineName.common + wgslByPipelineName[name] });
      pipelines[name] = await device.createComputePipelineAsync({
        layout: "auto", compute: { module, entryPoint: "main" } });
    }));
    return { device, pipelines, objects: new Map(), nextObject: 1, encoder: null, pass: null };
  }

  const isSoftwareAdapter = gpu => gpu.isFallbackAdapter || DUST_CPU_ADAPTER_NAMES.test(gpu.adapterName);

  async function openDust(opened, wgslByPipelineName) {
    const gpu = opened.gpu;
    if (!gpu) {
      throw gpuError(refuseDustWithout(opened),
                     (opened.detail || opened.error) + (opened.hasNoAdapter ? "; " + DUST_CHROMIUM_LINUX_GPU_FLAGS : ""));
    }
    if (isSoftwareAdapter(gpu)) {
      throw gpuError("dust removal needs a graphics card, and this browser runs WebGPU without one" +
                     DUST_CHROMIUM_LINUX_HINT,
                     "software adapter: " + gpu.adapterName + "; " + DUST_CHROMIUM_LINUX_GPU_FLAGS);
    }
    if (gpu.lostReason !== null) throw gpuError(GPU_STOPPED, "device lost: " + gpu.lostReason);
    if (!gpu.dust) gpu.dust = await compileDust(gpu.device, wgslByPipelineName);
    return gpu.adapterName;
  }

  function dustImports(gpuOrUndefined, memory) {
    const opened = () => {
      if (!gpuOrUndefined || !gpuOrUndefined.dust) throw gpuError("dust removal stopped", "dust pipelines not open");
      return gpuOrUndefined.dust;
    };
    const keep = (d, object) => {
      const id = d.nextObject++;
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
      dust_buffer(sizeBytes, usage) {
        const d = opened();
        if (gpuOrUndefined.lostReason !== null) return DUST_NO_GPU_OBJECT;
        try {
          return keep(d, d.device.createBuffer({ size: sizeBytes, usage }));
        } catch {
          return DUST_NO_GPU_OBJECT;
        }
      },
      dust_write(buffer, offsetBytes, bytes, lengthBytes) {
        const d = opened();
        d.device.queue.writeBuffer(d.objects.get(buffer), offsetBytes, memory().buffer, bytes, lengthBytes);
      },
      dust_bind(pipelineName, uniformBuffer, uniformOffsetBytes, uniformLengthBytes, storageBuffers, count) {
        const d = opened(), heap = new Uint8Array(memory().buffer);
        let end = pipelineName;
        while (heap[end]) end++;
        const pipeline = d.pipelines[new TextDecoder().decode(heap.subarray(pipelineName, end))];
        const entries = [{ binding: 0, resource: { buffer: d.objects.get(uniformBuffer),
                                                   offset: uniformOffsetBytes, size: uniformLengthBytes } }];
        new Uint32Array(memory().buffer, storageBuffers, count).forEach((id, i) =>
          entries.push({ binding: i + 1, resource: { buffer: d.objects.get(id) } }));
        return keep(d, { pipeline,
                         group: d.device.createBindGroup({ layout: pipeline.getBindGroupLayout(0), entries }) });
      },
      dust_dispatch(bindGroup, x, y, z) {
        const d = opened(), bound = d.objects.get(bindGroup);
        if (!d.pass) d.pass = encoderOf(d).beginComputePass();
        d.pass.setPipeline(bound.pipeline);
        d.pass.setBindGroup(0, bound.group);
        d.pass.dispatchWorkgroups(x, y, z);
      },
      dust_copy(from, fromOffsetBytes, to, toOffsetBytes, lengthBytes) {
        const d = opened();
        endPass(d);
        encoderOf(d).copyBufferToBuffer(d.objects.get(from), fromOffsetBytes, d.objects.get(to), toOffsetBytes,
                                        lengthBytes);
      },
      dust_submit() {
        const d = opened();
        endPass(d);
        if (d.encoder) d.device.queue.submit([d.encoder.finish()]);
        d.encoder = null;
      },
      dust_read: suspending(async (buffer, lengthBytes, into) => {
        const d = opened(), read = d.objects.get(buffer);
        try {
          await read.mapAsync(GPUMapMode.READ, 0, lengthBytes);
        } catch {
          return DUST_READ_REFUSED;
        }
        new Uint8Array(memory().buffer, into, lengthBytes).set(new Uint8Array(read.getMappedRange(0, lengthBytes)));
        read.unmap();
        return DUST_READ;
      }),
      dust_release(object) {
        const d = opened(), released = d.objects.get(object);
        d.objects.delete(object);
        if (released instanceof GPUBuffer) released.destroy();
      },
    };
  }

  return { open, reduceNoise, quantiseJpegBlocks, openDust, dustImports, isSoftwareAdapter };
})();
