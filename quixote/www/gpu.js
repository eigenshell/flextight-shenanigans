// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";
self.QxGpu = (() => {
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

  function pushScopesSinceARefusedStepThrowsNothing(device) {
    device.pushErrorScope("out-of-memory");
    device.pushErrorScope("validation");
  }

  async function open() {
    if (!self.navigator || !navigator.gpu) {
      return { error: "this browser has no WebGPU" };
    }
    const adapter = await navigator.gpu.requestAdapter({
      powerPreference: "high-performance" });
    if (!adapter) {
      return { error: "WebGPU gives no GPU adapter (Chromium on Linux: " +
                      "chrome://flags, enable-unsafe-webgpu and enable-vulkan)" };
    }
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
      return { error: "the GPU steps do not compile: " + errors[0].lineNum +
                      ":" + errors[0].linePos + " " + errors[0].message };
    }
    const step = (entry, bindingsInAutoLayout) => ({
      pipeline: device.createComputePipeline({
        layout: "auto", compute: { module, entryPoint: entry } }),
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
      throw new Error("the GPU was lost: " + gpu.lostReason);
    }
    const device = gpu.device;
    const settings = readQxGpuNoise(memory, qxGpuNoiseByteOffset);
    const band = bandRowsOrZeroForAsManyAsFit
      ? Math.max(bandRowsOrZeroForAsManyAsFit, BAND_ROWS_LEAST_SO_KEPT_ROWS_ARE_UNWRITTEN)
      : getBandRowsThatFitMemoryAndOneBinding(gpu, width);
    if (band < BAND_ROWS_LEAST_SO_KEPT_ROWS_ARE_UNWRITTEN) {
      throw new Error("gpu: a frame " + width + " wide does not fit");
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
          if (error) throw new Error("gpu (" + scope + "): " + error.message);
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

  return { open, reduceNoise };
})();
