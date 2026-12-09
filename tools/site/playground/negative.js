// SPDX-License-Identifier: GPL-2.0-or-later
"use strict";

const STRIP_COLUMNS = 666;
const STRIP_LINES_PER_MM = 525 / 25.4;
const STRIP_DARK_LEVEL = 400;
const STRIP_WHITE_LEVEL = 14000;
const STRIP_CALIBRATION_DARK_LINES = 200;
const STRIP_CALIBRATION_WHITE_LINES = 50;
const STRIP_META_TEXT = "px=666\nx=2\nbin=12\n";
const FIRST_FRAME_START_MM = 4;
const FRAME_PITCH_MM = 38;
const FILM_TAIL_MM = 4;
const FRAME_LENGTH_MM = 36;
const FRAME_FIRST_COLUMN = 60;
const FRAME_LAST_COLUMN = 560;
const FILM_FRAMES_URL = "film.json";
const PHOTO_VALUES = 256;
const PHOTO_DENSEST_DENSITY = 3;
const PHOTO_BASE_PERCENTILE = 0.995;
const PHOTO_HIGHLIGHT_PERCENTILE = 0.02;
const PHOTO_SHADOW_PERCENTILE = 0.99;
const PHOTO_CLIPPED_VALUE = 2;
const SAMPLES_PER_AXIS = 3;
const NEGATIVE_GAMMA = 0.78;
const HIGHLIGHT_REFLECTANCE = 0.9;
const SHADOW_REFLECTANCE = 0.03;
const BW_FILM_BASE_DENSITY = 0.25;
const SLIDE_MIN_DENSITY = 0.15;
const SLIDE_MAX_DENSITY = 3.1;
const SLIDE_GAMMA = 1.2;
const FRAME_WITH_DUST = 1;
const CCD_ROW_SPACING_LINES_AT_THIS_BIN = 1;
const DENSITY_TABLE_STEPS_PER_UNIT = 4096;
const DENSITY_TABLE_MAX = 6;

function linear_from_srgb_level(level) {
  const v = level / (PHOTO_VALUES - 1);
  return v <= 0.04045 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4);
}

const TRANSMISSION_BY_VALUE = Float64Array.from({ length: PHOTO_VALUES }, (_, value) => {
  const densest = Math.pow(10, -PHOTO_DENSEST_DENSITY);
  return densest + linear_from_srgb_level(value) * (1 - densest);
});

async function read_rgb_of_image(url) {
  const response = await fetch(url);
  if (!response.ok) throw new Error(url + ": " + response.status);
  const bitmap = await createImageBitmap(await response.blob(), { colorSpaceConversion: "none", premultiplyAlpha: "none" });
  const canvas = new OffscreenCanvas(bitmap.width, bitmap.height);
  const context = canvas.getContext("2d", { willReadFrequently: true });
  context.drawImage(bitmap, 0, 0);
  const rgba = context.getImageData(0, 0, bitmap.width, bitmap.height).data;
  const rgb = new Uint8Array(bitmap.width * bitmap.height * 3);
  for (let from = 0, to = 0; from < rgba.length; from += 4, to += 3) {
    rgb[to] = rgba[from];
    rgb[to + 1] = rgba[from + 1];
    rgb[to + 2] = rgba[from + 2];
  }
  bitmap.close();
  return { width: canvas.width, height: canvas.height, rgb };
}

async function read_film_frames() {
  const film_url = new URL(FILM_FRAMES_URL, document.baseURI);
  const response = await fetch(film_url);
  if (!response.ok) throw new Error(film_url + ": " + response.status);
  const film = await response.json();
  if (!film.frames || !film.frames.length) throw new Error("film.json has no frames");
  const photos = await Promise.all(film.frames.map((frame) => read_rgb_of_image(new URL(frame, film_url))));
  return { photos, rotate: film.frames.map((_, index) => (film.demo_rotate || [])[index] || 0) };
}

function value_at_percentile(photos, channel, percentile, without_clipped) {
  const counts = new Float64Array(PHOTO_VALUES);
  let pixels = 0;
  for (const photo of photos)
    for (let at = 0; at < photo.rgb.length; at += 3) {
      const rgb = photo.rgb;
      if (without_clipped && Math.min(rgb[at], rgb[at + 1], rgb[at + 2]) <= PHOTO_CLIPPED_VALUE) continue;
      counts[rgb[at + channel]]++;
      pixels++;
    }
  let seen = 0, value = 0;
  while (value < PHOTO_VALUES - 1 && (seen += counts[value]) < pixels * percentile) value++;
  return value;
}

function photo_transmission(photo, x, y, channel) {
  const right = photo.width - 1, bottom = photo.height - 1;
  x = Math.min(Math.max(x, 0), right);
  y = Math.min(Math.max(y, 0), bottom);
  const left = Math.floor(x), top = Math.floor(y);
  const next_column = Math.min(left + 1, right), next_row = Math.min(top + 1, bottom);
  const across = x - left, down = y - top;
  const at = (row, column) => TRANSMISSION_BY_VALUE[photo.rgb[(row * photo.width + column) * 3 + channel]];
  const upper = at(top, left) + (at(top, next_column) - at(top, left)) * across;
  const lower = at(next_row, left) + (at(next_row, next_column) - at(next_row, left)) * across;
  return upper + (lower - upper) * down;
}

function film_density_from_reflectance(mode, reflectance) {
  const safe = reflectance.map((r) => Math.max(r, 0.002));
  if (mode === "slide")
    return safe.map((r) => Math.min(SLIDE_MAX_DENSITY, SLIDE_MIN_DENSITY - SLIDE_GAMMA * Math.log10(r) * 0.95));
  const luminance = 0.2126 * safe[0] + 0.7152 * safe[1] + 0.0722 * safe[2];
  const density = BW_FILM_BASE_DENSITY + NEGATIVE_GAMMA * (Math.log10(luminance) + 2.2);
  return [density, density, density];
}

function make_strip(mode, photos) {
  const lines_per_frame = Math.round(FRAME_LENGTH_MM * STRIP_LINES_PER_MM);
  const frame_columns = FRAME_LAST_COLUMN - FRAME_FIRST_COLUMN;
  const frame_first_lines = photos.map((_, index) => Math.round((FIRST_FRAME_START_MM + index * FRAME_PITCH_MM) * STRIP_LINES_PER_MM));
  const strip_lines = Math.round((FIRST_FRAME_START_MM + (photos.length - 1) * FRAME_PITCH_MM + FRAME_LENGTH_MM + FILM_TAIL_MM) * STRIP_LINES_PER_MM);
  const base_density = [0, 1, 2].map((channel) => -Math.log10(TRANSMISSION_BY_VALUE[value_at_percentile(photos, channel, PHOTO_BASE_PERCENTILE)]));
  const density_at = (photo, channel, percentile) =>
    -Math.log10(TRANSMISSION_BY_VALUE[value_at_percentile([photo], channel, percentile, true)]);
  const levels = photos.map((photo) => [0, 1, 2].map((channel) =>
    [density_at(photo, channel, PHOTO_HIGHLIGHT_PERCENTILE), density_at(photo, channel, PHOTO_SHADOW_PERCENTILE)]));
  const density_from_negative = (negative, frame_index) => {
    if (mode === "negative") return negative;
    const reflectance = negative.map((density, channel) => {
      const [highlight, shadow] = levels[frame_index][channel];
      const along = Math.max(0, (highlight - density) / Math.max(highlight - shadow, 0.05));
      return HIGHLIGHT_REFLECTANCE * Math.pow(SHADOW_REFLECTANCE / HIGHLIGHT_REFLECTANCE, along);
    });
    return film_density_from_reflectance(mode, reflectance);
  };
  const unexposed = mode === "negative" ? base_density
    : mode === "slide" ? [SLIDE_MAX_DENSITY, SLIDE_MAX_DENSITY, SLIDE_MAX_DENSITY]
    : [BW_FILM_BASE_DENSITY, BW_FILM_BASE_DENSITY, BW_FILM_BASE_DENSITY];
  const placements = photos.map((photo) => {
    const pixels_per_line = Math.max(photo.width / lines_per_frame, photo.height / frame_columns);
    return { photo, pixels_per_line,
             first_line: (lines_per_frame - photo.width / pixels_per_line) / 2,
             first_column: (frame_columns - photo.height / pixels_per_line) / 2 };
  });
  const density_by_sample = new Float32Array(strip_lines * STRIP_COLUMNS * 3);
  const negative = [0, 0, 0];
  for (let line = 0; line < strip_lines; line++) {
    const frame_index = frame_first_lines.findIndex((first) => line >= first && line < first + lines_per_frame);
    const place = placements[frame_index];
    for (let column = 0; column < STRIP_COLUMNS; column++) {
      let density = unexposed;
      if (place && column >= FRAME_FIRST_COLUMN && column < FRAME_LAST_COLUMN) {
        const x = (lines_per_frame - (line - frame_first_lines[frame_index]) - place.first_line) * place.pixels_per_line;
        const y = (column - FRAME_FIRST_COLUMN - place.first_column) * place.pixels_per_line;
        if (x >= 0 && y >= 0 && x < place.photo.width && y < place.photo.height) {
          for (let channel = 0; channel < 3; channel++) {
            let transmission = 0;
            for (let row = 0; row < SAMPLES_PER_AXIS; row++)
              for (let step = 0; step < SAMPLES_PER_AXIS; step++)
                transmission += photo_transmission(place.photo,
                  x + place.pixels_per_line * ((step + 0.5) / SAMPLES_PER_AXIS - 0.5) - 0.5,
                  y + place.pixels_per_line * ((row + 0.5) / SAMPLES_PER_AXIS - 0.5) - 0.5, channel);
            negative[channel] = -Math.log10(transmission / (SAMPLES_PER_AXIS * SAMPLES_PER_AXIS));
          }
          density = density_from_negative(negative, frame_index);
        }
      }
      const at = (line * STRIP_COLUMNS + column) * 3;
      for (let channel = 0; channel < 3; channel++) density_by_sample[at + channel] = density[channel];
    }
  }
  const level_by_density_step = new Uint16Array(DENSITY_TABLE_MAX * DENSITY_TABLE_STEPS_PER_UNIT + 1);
  for (let step = 0; step < level_by_density_step.length; step++)
    level_by_density_step[step] = Math.round(STRIP_DARK_LEVEL +
      Math.pow(10, -step / DENSITY_TABLE_STEPS_PER_UNIT) * (STRIP_WHITE_LEVEL - STRIP_DARK_LEVEL));
  const transmission_level = (density) => {
    const step = Math.round(density * DENSITY_TABLE_STEPS_PER_UNIT);
    return level_by_density_step[step < 0 ? 0 : Math.min(step, level_by_density_step.length - 1)];
  };
  const raw = new Uint16Array(strip_lines * STRIP_COLUMNS * 3);
  for (let line = 0; line < strip_lines; line++)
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
    frame_with_dust: FRAME_WITH_DUST,
  };
}
