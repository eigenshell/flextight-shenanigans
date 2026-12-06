// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const STRIP_COLUMNS = 666;
const STRIP_LINES_PER_MM = 525 / 25.4;
const STRIP_LINES = 2480;
const STRIP_DARK_LEVEL = 400;
const STRIP_WHITE_LEVEL = 14000;
const STRIP_CALIBRATION_DARK_LINES = 200;
const STRIP_CALIBRATION_WHITE_LINES = 50;
const STRIP_META_TEXT = "px=666\nx=2\nbin=12\n";
const FRAME_STARTS_MM = [4, 42, 80];
const FRAME_LENGTH_MM = 36;
const FRAME_FIRST_COLUMN = 60;
const FRAME_LAST_COLUMN = 560;
const NEGATIVE_FILM_BASE_DENSITY = [0.21, 0.40, 0.60];
const NEGATIVE_GAMMA = 0.78;
const BW_FILM_BASE_DENSITY = 0.25;
const SLIDE_MIN_DENSITY = 0.15;
const SLIDE_MAX_DENSITY = 3.1;
const SLIDE_GAMMA = 1.2;
const GRAIN_DENSITY_SIGMA = 0.012;
const DUST_DENSITY = 1.1;
const LENS_BLUR_PASSES = 2;
const SCENE_FRAME_WITH_DUST = 3;
const CCD_ROW_SPACING_LINES_AT_THIS_BIN = 1;
const DENSITY_TABLE_STEPS_PER_UNIT = 4096;
const DENSITY_TABLE_MAX = 6;
const GRAIN_TABLE_SIZE = 65536;

const COLOUR_CHART_SRGB = [
  [115, 82, 68], [194, 150, 130], [98, 122, 157], [87, 108, 67], [133, 128, 177], [103, 189, 170],
  [214, 126, 44], [80, 91, 166], [193, 90, 99], [94, 60, 108], [157, 188, 64], [224, 163, 46],
  [56, 61, 150], [70, 148, 73], [175, 54, 60], [231, 199, 31], [187, 86, 149], [8, 133, 161],
  [243, 243, 242], [200, 200, 200], [160, 160, 160], [122, 122, 121], [85, 85, 85], [52, 52, 52],
];

function linear_from_srgb_level(level) {
  const v = level / 255;
  return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4);
}

function make_random_numbers(seed) {
  let state = seed >>> 0;
  const next = () => {
    state = (state + 0x6d2b79f5) >>> 0;
    let t = state;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
  const normal = () => {
    const a = Math.max(next(), 1e-9), b = next();
    return Math.sqrt(-2 * Math.log(a)) * Math.cos(2 * Math.PI * b);
  };
  return { next, normal };
}

function colour_chart_reflectance(along, across) {
  const inset = 0.06, cell_along = (1 - 2 * inset) / 6, cell_across = (1 - 2 * inset) / 4.6;
  const surround = [0.18, 0.18, 0.18];
  const ramp_top = inset + 4 * cell_across + 0.02;
  if (across >= ramp_top && across < 1 - inset && along >= inset && along < 1 - inset) {
    const step = Math.floor(((along - inset) / (1 - 2 * inset)) * 12);
    const grey = 0.03 * Math.pow(0.9 / 0.03, step / 11);
    return [grey, grey, grey];
  }
  const column = Math.floor((along - inset) / cell_along), row = Math.floor((across - inset) / cell_across);
  if (column < 0 || column > 5 || row < 0 || row > 3) return surround;
  const inside_along = (along - inset) / cell_along - column, inside_across = (across - inset) / cell_across - row;
  if (inside_along < 0.08 || inside_along > 0.92 || inside_across < 0.08 || inside_across > 0.92) return surround;
  return COLOUR_CHART_SRGB[row * 6 + column].map(linear_from_srgb_level);
}

function is_inside_ellipse(along, across, centre_along, centre_across, radius_along, radius_across) {
  const a = (along - centre_along) / radius_along, b = (across - centre_across) / radius_across;
  return a * a + b * b <= 1;
}

function outdoor_scene_reflectance(along, across, texture) {
  if (is_inside_ellipse(along, across, 0.36, 0.42, 0.075, 0.13)) return [0.62, 0.42, 0.33];
  if (is_inside_ellipse(along, across, 0.36, 0.32, 0.085, 0.09)) return [0.06, 0.04, 0.03];
  if (along > 0.27 && along < 0.45 && across > 0.53 && across < 0.8) return [0.08, 0.12, 0.35];
  if (is_inside_ellipse(along, across, 0.7, 0.7, 0.06, 0.09)) return [0.55, 0.05, 0.04];
  if (along > 0.8 && along < 0.93 && across > 0.45 && across < 0.62) return [0.88, 0.88, 0.86];
  if (along > 0.06 && along < 0.16 && across > 0.55 && across < 0.95) return [0.02, 0.02, 0.025];
  if (across < 0.45) {
    const height = across / 0.45;
    return [0.18 + 0.5 * height, 0.32 + 0.45 * height, 0.75 + 0.15 * height];
  }
  const leaf = 0.75 + 0.5 * texture;
  return [0.05 * leaf, 0.16 * leaf, 0.04 * leaf];
}

function film_density_from_reflectance(mode, reflectance) {
  const safe = reflectance.map((r) => Math.max(r, 0.002));
  if (mode === "slide")
    return safe.map((r) => Math.min(SLIDE_MAX_DENSITY, SLIDE_MIN_DENSITY - SLIDE_GAMMA * Math.log10(r) * 0.95));
  if (mode === "bw") {
    const luminance = 0.2126 * safe[0] + 0.7152 * safe[1] + 0.0722 * safe[2];
    const density = BW_FILM_BASE_DENSITY + NEGATIVE_GAMMA * (Math.log10(luminance) + 2.2);
    return [density, density, density];
  }
  return safe.map((r, channel) =>
    NEGATIVE_FILM_BASE_DENSITY[channel] + Math.max(0, NEGATIVE_GAMMA * (Math.log10(r) + 2.2)));
}

function unexposed_film_density(mode) {
  if (mode === "slide") return [SLIDE_MAX_DENSITY, SLIDE_MAX_DENSITY, SLIDE_MAX_DENSITY];
  if (mode === "bw") return [BW_FILM_BASE_DENSITY, BW_FILM_BASE_DENSITY, BW_FILM_BASE_DENSITY];
  return NEGATIVE_FILM_BASE_DENSITY.slice();
}

function make_dust_mask(lines, columns, random) {
  const mask = new Float32Array(lines * columns);
  const stamp = (line, column, radius) => {
    const reach = Math.ceil(radius + 1);
    for (let dl = -reach; dl <= reach; dl++)
      for (let dc = -reach; dc <= reach; dc++) {
        const l = Math.round(line + dl), c = Math.round(column + dc);
        if (l < 0 || l >= lines || c < 0 || c >= columns) continue;
        const cover = Math.min(1, Math.max(0, radius + 0.5 - Math.hypot(dl, dc)));
        mask[l * columns + c] = Math.max(mask[l * columns + c], cover);
      }
  };
  for (let speck = 0; speck < 70; speck++)
    stamp(random.next() * lines, random.next() * columns, 0.6 + 2.2 * Math.pow(random.next(), 2));
  for (let hair = 0; hair < 3; hair++) {
    let line = random.next() * lines, column = random.next() * columns, heading = random.next() * Math.PI * 2;
    const length = 90 + random.next() * 160;
    for (let step = 0; step < length; step++) {
      heading += (random.next() - 0.5) * 0.18;
      line += Math.sin(heading);
      column += Math.cos(heading);
      stamp(line, column, 0.7);
    }
  }
  return mask;
}

function soften_like_the_scanner_lens(density_by_sample) {
  const row = STRIP_COLUMNS * 3;
  const copy = density_by_sample.slice();
  for (let line = 1; line < STRIP_LINES - 1; line++)
    for (let column = 1; column < STRIP_COLUMNS - 1; column++)
      for (let channel = 0; channel < 3; channel++) {
        const at = line * row + column * 3 + channel;
        density_by_sample[at] = 0.25 * copy[at] +
          0.125 * (copy[at - 3] + copy[at + 3] + copy[at - row] + copy[at + row]) +
          0.0625 * (copy[at - row - 3] + copy[at - row + 3] + copy[at + row - 3] + copy[at + row + 3]);
      }
}

function make_test_strip(mode) {
  const random = make_random_numbers(20261204);
  const lines_per_frame = Math.round(FRAME_LENGTH_MM * STRIP_LINES_PER_MM);
  const frame_columns = FRAME_LAST_COLUMN - FRAME_FIRST_COLUMN;
  const dust = make_dust_mask(lines_per_frame, frame_columns, random);
  const density_by_sample = new Float32Array(STRIP_LINES * STRIP_COLUMNS * 3);
  const unexposed = unexposed_film_density(mode);
  const level_by_density_step = new Uint16Array(DENSITY_TABLE_MAX * DENSITY_TABLE_STEPS_PER_UNIT + 1);
  for (let step = 0; step < level_by_density_step.length; step++)
    level_by_density_step[step] = Math.round(STRIP_DARK_LEVEL +
      Math.pow(10, -step / DENSITY_TABLE_STEPS_PER_UNIT) * (STRIP_WHITE_LEVEL - STRIP_DARK_LEVEL));
  const transmission_level = (density) => {
    const step = Math.round(density * DENSITY_TABLE_STEPS_PER_UNIT);
    return level_by_density_step[step < 0 ? 0 : Math.min(step, level_by_density_step.length - 1)];
  };
  const grain_table = new Float32Array(GRAIN_TABLE_SIZE);
  for (let i = 0; i < GRAIN_TABLE_SIZE; i++) grain_table[i] = GRAIN_DENSITY_SIGMA * random.normal();
  let grain_at = 0;
  const frame_first_lines = FRAME_STARTS_MM.map((mm) => Math.round(mm * STRIP_LINES_PER_MM));
  for (let line = 0; line < STRIP_LINES; line++) {
    const frame_index = frame_first_lines.findIndex((first) => line >= first && line < first + lines_per_frame);
    const line_in_frame = frame_index < 0 ? 0 : line - frame_first_lines[frame_index];
    for (let column = 0; column < STRIP_COLUMNS; column++) {
      let density = unexposed;
      const is_in_picture = frame_index >= 0 && column >= FRAME_FIRST_COLUMN && column < FRAME_LAST_COLUMN;
      if (is_in_picture) {
        const along = line_in_frame / lines_per_frame, across = (column - FRAME_FIRST_COLUMN) / frame_columns;
        const reflectance = frame_index === 0 ? colour_chart_reflectance(along, across)
          : outdoor_scene_reflectance(along, across, Math.sin(line * 0.21) * Math.cos(column * 0.17));
        density = film_density_from_reflectance(mode, reflectance);
      }
      const at = (line * STRIP_COLUMNS + column) * 3;
      for (let channel = 0; channel < 3; channel++) density_by_sample[at + channel] = density[channel];
    }
  }
  for (let pass = 0; pass < LENS_BLUR_PASSES; pass++) soften_like_the_scanner_lens(density_by_sample);
  for (let line = 0; line < STRIP_LINES; line++) {
    const frame_index = frame_first_lines.findIndex((first) => line >= first && line < first + lines_per_frame);
    const has_dust = frame_index + 1 === SCENE_FRAME_WITH_DUST;
    const line_in_frame = has_dust ? line - frame_first_lines[frame_index] : 0;
    for (let column = 0; column < STRIP_COLUMNS; column++) {
      grain_at = (grain_at + 1 + ((line * 7919 + column * 104729) & 1023)) & (GRAIN_TABLE_SIZE - 1);
      const grain = grain_table[grain_at];
      const is_in_picture = column >= FRAME_FIRST_COLUMN && column < FRAME_LAST_COLUMN;
      const dust_cover = has_dust && is_in_picture ? dust[line_in_frame * frame_columns + column - FRAME_FIRST_COLUMN] : 0;
      const at = (line * STRIP_COLUMNS + column) * 3;
      for (let channel = 0; channel < 3; channel++) density_by_sample[at + channel] += grain + dust_cover * DUST_DENSITY;
    }
  }
  const raw = new Uint16Array(STRIP_LINES * STRIP_COLUMNS * 3);
  for (let line = 0; line < STRIP_LINES; line++)
    for (let channel = 0; channel < 3; channel++) {
      const lines_read_early = (2 - channel) * CCD_ROW_SPACING_LINES_AT_THIS_BIN;
      const scene_line = Math.max(0, line - lines_read_early);
      for (let column = 0; column < STRIP_COLUMNS; column++)
        raw[(line * STRIP_COLUMNS + column) * 3 + channel] =
          transmission_level(density_by_sample[(scene_line * STRIP_COLUMNS + column) * 3 + channel]);
    }
  const calibration = new Uint16Array((STRIP_CALIBRATION_DARK_LINES + STRIP_CALIBRATION_WHITE_LINES) * STRIP_COLUMNS * 3);
  calibration.fill(STRIP_DARK_LEVEL, 0, STRIP_CALIBRATION_DARK_LINES * STRIP_COLUMNS * 3);
  calibration.fill(STRIP_WHITE_LEVEL, STRIP_CALIBRATION_DARK_LINES * STRIP_COLUMNS * 3);
  return {
    raw: new Uint8Array(raw.buffer),
    calibration: new Uint8Array(calibration.buffer),
    meta: STRIP_META_TEXT,
    bytes_per_line: STRIP_COLUMNS * 6,
    frame_with_dust: SCENE_FRAME_WITH_DUST,
  };
}
