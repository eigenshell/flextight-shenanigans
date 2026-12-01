/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_dust_plan: one frame's dust removal planned for the page's GPU
 * (qx_dust_plan.h). Every number here is the one the page's old dust.js
 * worked out as it went (its dustMake, tileRow, tile and repair). */
#include "qx_dust_plan.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "ft_text.h"
#include "qx_json.h"

/* the resolutions the network was measured at: the preview (525) and
 * index.html's PPI; the scale plane is log2(6300 / ppi) / 4 */
static const int32_t PPIS[] = {525,  1220, 1730, 2450, 3000,
                               3460, 4000, 4800, 6300};
/* the resolution of the scale plane's 0, and its halvings per unit */
#define SCALE_PPI 6300.0
#define SCALE_HALVINGS 4.0
/* a tile with its context, pixels per side */
#define SPAN (QX_DUST_TILE + 2 * QX_DUST_MARGIN)
/* the input rows a band holds at most: the last 2 reach rows of the row
 * of tiles above, a tile, its margin below */
#define BAND_ROWS_MOST (2 * QX_DUST_REACH + QX_DUST_TILE + QX_DUST_MARGIN)
/* a lift's rows: those carried from the band above, a tile */
#define LIFT_ROWS (2 * QX_DUST_REACH + QX_DUST_TILE)
/* a repair plane's rows: a sub-band with its reach both ways */
#define PLANE_ROWS_MOST (QX_DUST_SUB + 2 * QX_DUST_REACH)
/* bytes per lift pixel: three float16s and a spare one */
#define LIFT_PIXEL_BYTES 8
/* the samples per pixel (RGB) */
#define COLOURS 3
/* a shader's workgroup side (16 x 16), and the out shader's size */
#define GROUP_SIDE 16
#define OUT_GROUP 256
/* GPU buffer sizes: whole multiples of 16 bytes, at least 16 */
#define BUFFER_ALIGN 16
/* the uniform words a dispatch takes at most */
#define WORDS_MOST 16

/* What every part of the plan reads: the frame and the network. */
typedef struct frame_plan {
  /* the frame's columns and rows */
  uint32_t columns;
  uint32_t rows;
  /* the scale plane's value (a float32) as its bits */
  uint32_t scale_bits;
  /* the network's convs and where their weights start */
  qx_dust_model network;
  /* each blur's taps in the kernels buffer */
  qx_dust_taps taps[QX_DUST_BLURS];
  /* the grows' ellipses of radius 1 and 2, as bits */
  uint32_t ellipse[3];
} frame_plan;

/* JS's String(number), for a refusal: whole numbers as digits, others
 * the shortest text that reads back */
static void write_js_number(double number, ft_text_buffer* buffer) {
  if(isnan(number)) {
    ft_append_text(buffer, "NaN");
  } else if(isinf(number)) {
    ft_append_text(buffer, number > 0 ? "Infinity" : "-Infinity");
  } else if(number == 0) {
    /* -0 too: JS writes it "0" */
    ft_append_text(buffer, "0");
  } else if(number == floor(number)) {
    qx_json_write_js_whole(number, buffer);
  } else {
    for(int digits = 1; digits <= 17; digits++) {
      char text[32];
      ft_text_buffer try_buffer = {text, sizeof text, 0};
      ft_append_format(&try_buffer, "%.*g", digits, number);
      if(strtod(text, NULL) == number || digits == 17) {
        ft_append_text(buffer, text);
        return;
      }
    }
  }
}

int qx_dust_plan_check(int32_t columns, int32_t rows, double ppi,
                       ft_err* error) {
  if(columns < QX_DUST_MIN_SIDE || rows < QX_DUST_MIN_SIDE) {
    return ft_fail(error,
                   "a frame of %ld x %ld pixels is too small for dust "
                   "removal",
                   (long)columns, (long)rows);
  }
  size_t count = sizeof PPIS / sizeof PPIS[0];
  for(size_t n = 0; n < count; n++) {
    if(ppi == PPIS[n]) return 0;
  }
  char text[160];
  ft_text_buffer refusal = {text, sizeof text, 0};
  ft_append_text(&refusal, "dust removal is not measured at ");
  write_js_number(ppi, &refusal);
  ft_append_text(&refusal, " ppi (only ");
  for(size_t n = 0; n < count; n++) {
    ft_append_format(&refusal, "%s%ld", n > 0 ? ", " : "", (long)PPIS[n]);
  }
  ft_append_text(&refusal, ")");
  return ft_fail(error, "%s", text);
}

static uint32_t smallest(uint32_t a, uint32_t b) { return a < b ? a : b; }

static uint32_t largest(int64_t a, int64_t b) {
  /* safe: every caller's larger value is a frame row or column */
  return (uint32_t)(a > b ? a : b);
}

/* workgroups of 16 over count */
static uint32_t groups_of(uint32_t count) {
  return (count + GROUP_SIDE - 1) / GROUP_SIDE;
}

/* a GPU buffer's size for bytes */
static uint64_t buffer_bytes(uint64_t bytes) {
  uint64_t size = (bytes + BUFFER_ALIGN - 1) / BUFFER_ALIGN * BUFFER_ALIGN;
  return size > BUFFER_ALIGN ? size : BUFFER_ALIGN;
}

/* bytes of count 16-bit samples as whole u32s */
static uint64_t packed_bytes(uint64_t samples) { return (samples + 1) / 2 * 4; }

/* one dispatch onto buffer: its slot (name, or name and a number when
 * number >= 0), workgroups and words; first: the list's first */
static void write_dispatch(ft_text_buffer* buffer, bool first, const char* slot,
                           int32_t number, const uint32_t groups[3],
                           const uint32_t* words, size_t word_count) {
  ft_append_format(buffer, "%s{\"slot\":\"%s", first ? "" : ",", slot);
  if(number >= 0) ft_append_format(buffer, "%ld", (long)number);
  ft_append_format(buffer, "\",\"groups\":[%lu,%lu,%lu],\"words\":[",
                   (unsigned long)groups[0], (unsigned long)groups[1],
                   (unsigned long)groups[2]);
  for(size_t i = 0; i < word_count; i++) {
    ft_append_format(buffer, "%s%lu", i > 0 ? "," : "",
                     (unsigned long)words[i]);
  }
  ft_append_text(buffer, "]}");
}

/* a blur's words: over width x rows, c planes, along axis (0 x, 1 y),
 * the rows from frame row top of a frame frame_rows high, the planes from
 * float source_at, into float target_at */
static size_t blur_words(uint32_t* words, uint32_t width, uint32_t rows,
                         uint32_t planes, uint32_t axis, uint32_t top,
                         uint32_t frame_rows, const qx_dust_taps* taps,
                         uint32_t source_at, uint32_t target_at) {
  const uint32_t values[] = {width,     rows,       planes,       axis,
                             top,       frame_rows, taps->radius, taps->at,
                             source_at, target_at};
  memcpy(words, values, sizeof values);
  return sizeof values / sizeof values[0];
}

/* a 3x3 conv's words: conv number n over width x height; up: the first
 * of an up block (its input a the level below, below_width x
 * below_height, read bilinearly, then the skip) */
static size_t conv_words(uint32_t* words, const qx_dust_model* network, int n,
                         uint32_t width, uint32_t height, bool up, int level,
                         uint32_t below_width, uint32_t below_height) {
  const qx_dust_shape* shape = &network->shapes[n];
  /* the weights as vec4s */
  uint32_t weights_at = network->weights_at[n] / 4;
  uint32_t biases_at = network->biases_at[n];
  /* each conv is followed by a ReLU */
  const uint32_t RELU = 1;
  if(up) {
    const uint32_t values[] = {width,
                               height,
                               network->widths[level + 1],
                               network->widths[level],
                               shape->out,
                               weights_at,
                               biases_at,
                               RELU,
                               below_width,
                               below_height,
                               1};
    memcpy(words, values, sizeof values);
    return sizeof values / sizeof values[0];
  }
  const uint32_t values[] = {width,      height,     shape->in, 0,
                             shape->out, weights_at, biases_at, RELU,
                             0,          0,          0};
  memcpy(words, values, sizeof values);
  return sizeof values / sizeof values[0];
}

/* one tile onto buffer: its own pixels rows tile_top .. tile_bottom,
 * columns left .. left + QX_DUST_TILE; the band from frame row band_top,
 * the lift from frame row band_top too, lift its number */
static void write_tile(const frame_plan* plan, ft_text_buffer* buffer,
                       uint32_t tile_top, uint32_t tile_bottom,
                       uint32_t band_top, uint32_t left, uint32_t lift,
                       bool first) {
  uint32_t context_top = largest((int64_t)tile_top - QX_DUST_MARGIN, 0);
  uint32_t context_bottom = smallest(plan->rows, tile_bottom + QX_DUST_MARGIN);
  uint32_t context_left = largest((int64_t)left - QX_DUST_MARGIN, 0);
  uint32_t context_right =
    smallest(plan->columns, left + QX_DUST_TILE + QX_DUST_MARGIN);
  uint32_t width = context_right - context_left;
  uint32_t height = context_bottom - context_top;
  uint32_t own_columns = smallest(QX_DUST_TILE, plan->columns - left);
  /* each level's size: halved, rounded down */
  uint32_t widths[QX_DUST_LEVELS];
  uint32_t heights[QX_DUST_LEVELS];
  widths[0] = width;
  heights[0] = height;
  for(int k = 1; k < QX_DUST_LEVELS; k++) {
    widths[k] = widths[k - 1] >> 1;
    heights[k] = heights[k - 1] >> 1;
  }
  const qx_dust_model* network = &plan->network;
  ft_append_format(buffer, "%s{\"median\":[%lu,%lu,%lu,%lu],\"dispatches\":[",
                   first ? "" : ",", (unsigned long)context_top,
                   (unsigned long)context_bottom, (unsigned long)context_left,
                   (unsigned long)context_right);
  uint32_t words[WORDS_MOST];
  uint32_t groups[3] = {groups_of(width), groups_of(height), 1};
  /* the medians' words are 0 here: the page fills them in */
  const uint32_t prep[] = {plan->columns,
                           context_left,
                           context_top - band_top,
                           width,
                           height,
                           0,
                           0,
                           0,
                           plan->scale_bits};
  write_dispatch(buffer, true, "prep", -1, groups, prep,
                 sizeof prep / sizeof prep[0]);
  const qx_dust_taps* input = &plan->taps[QX_DUST_BLUR_INPUT];
  size_t count = blur_words(words, width, height, 3, 0, 0, height, input, 0, 0);
  write_dispatch(buffer, false, "blurX", -1, groups, words, count);
  count = blur_words(words, width, height, 3, 1, 0, height, input, 0,
                     3 * width * height);
  write_dispatch(buffer, false, "blurY", -1, groups, words, count);
  /* the convs in dust.bin's order: down 0..4, then up 3..0 (the first
   * of each up block reads the level below, bilinearly, then the skip) */
  int n = 0;
  for(int k = 0; k < QX_DUST_LEVELS; k++) {
    if(k > 0) {
      const uint32_t pool[] = {widths[k], heights[k], widths[k - 1],
                               heights[k - 1]};
      const uint32_t pool_groups[3] = {
        groups_of(widths[k]), groups_of(heights[k]), network->widths[k - 1]};
      write_dispatch(buffer, false, "pool", k, pool_groups, pool, 4);
    }
    const uint32_t conv_groups[3] = {groups_of(widths[k]),
                                     groups_of(heights[k]),
                                     network->widths[k] / GROUP_SIDE};
    for(int q = 0; q < 2; q++, n++) {
      count =
        conv_words(words, network, n, widths[k], heights[k], false, k, 0, 0);
      write_dispatch(buffer, false, "conv", n, conv_groups, words, count);
    }
  }
  for(int k = QX_DUST_LEVELS - 2; k >= 0; k--) {
    const uint32_t conv_groups[3] = {groups_of(widths[k]),
                                     groups_of(heights[k]),
                                     network->widths[k] / GROUP_SIDE};
    for(int q = 0; q < 2; q++, n++) {
      count = conv_words(words, network, n, widths[k], heights[k], q == 0, k,
                         widths[k + 1], heights[k + 1]);
      write_dispatch(buffer, false, "conv", n, conv_groups, words, count);
    }
  }
  /* the last 1x1 conv: its weights as floats */
  const uint32_t head[] = {width,
                           height,
                           left - context_left,
                           tile_top - context_top,
                           own_columns,
                           tile_bottom - tile_top,
                           plan->columns,
                           left,
                           tile_top - band_top,
                           network->weights_at[n],
                           network->biases_at[n]};
  const uint32_t head_groups[3] = {groups_of(own_columns),
                                   groups_of(tile_bottom - tile_top), 1};
  write_dispatch(buffer, false, "head", (int32_t)lift, head_groups, head,
                 sizeof head / sizeof head[0]);
  ft_append_text(buffer, "]}");
}

/* one sub-band onto buffer: output rows from .. to, the band's input and
 * the lift from frame row band_top, lift its number */
static void write_sub(const frame_plan* plan, ft_text_buffer* buffer,
                      uint32_t from, uint32_t to, uint32_t band_top,
                      uint32_t lift, bool first) {
  uint32_t width = plan->columns;
  uint32_t frame_rows = plan->rows;
  uint32_t sub_top = largest((int64_t)from - QX_DUST_REACH, 0);
  uint32_t rows = smallest(frame_rows, to + QX_DUST_REACH) - sub_top;
  uint64_t samples = (uint64_t)(to - from) * width * COLOURS;
  /* safe: a sub-band's output fits its buffer, far below 2^32 bytes */
  uint32_t out_words = (uint32_t)((samples + 1) / 2);
  ft_append_format(buffer, "%s{\"read\":%lu,\"bytes\":%llu,\"dispatches\":[",
                   first ? "" : ",", (unsigned long)out_words * 4,
                   (unsigned long long)samples * 2);
  /* the repair's shaders' words: the sub-band, the lift's and the
   * band's first rows, the output rows, a grow's radius and ellipse */
  const uint32_t plain[] = {width,    rows,     sub_top, frame_rows,
                            band_top, band_top, from,    to - from};
  size_t base_count = sizeof plain / sizeof plain[0];
  uint32_t words[WORDS_MOST];
  memcpy(words, plain, sizeof plain);
  const uint32_t groups[3] = {groups_of(width), groups_of(rows), 1};
  write_dispatch(buffer, true, "accept", (int32_t)lift, groups, plain,
                 base_count);
  write_dispatch(buffer, false, "spots", -1, groups, plain, base_count);
  /* the spots grown by 2, then 1 more for the gate's edge */
  words[base_count] = 2;
  words[base_count + 1] = plan->ellipse[2];
  write_dispatch(buffer, false, "grow", -1, groups, words, base_count + 2);
  words[base_count] = 1;
  words[base_count + 1] = plan->ellipse[1];
  write_dispatch(buffer, false, "edgeGrow", -1, groups, words, base_count + 2);
  uint32_t blur[WORDS_MOST];
  const qx_dust_taps* gate = &plan->taps[QX_DUST_BLUR_GATE];
  const qx_dust_taps* weight = &plan->taps[QX_DUST_BLUR_WEIGHT];
  const qx_dust_taps* colour = &plan->taps[QX_DUST_BLUR_COLOUR];
  size_t count =
    blur_words(blur, width, rows, 1, 0, sub_top, frame_rows, gate, 0, 0);
  write_dispatch(buffer, false, "edgeX", -1, groups, blur, count);
  blur_words(blur, width, rows, 1, 1, sub_top, frame_rows, gate, 0, 0);
  write_dispatch(buffer, false, "edgeY", -1, groups, blur, count);
  words[base_count] = 2;
  words[base_count + 1] = plan->ellipse[2];
  write_dispatch(buffer, false, "weightGrow", -1, groups, words,
                 base_count + 2);
  blur_words(blur, width, rows, 1, 0, sub_top, frame_rows, weight, 0, 0);
  write_dispatch(buffer, false, "weightX", -1, groups, blur, count);
  blur_words(blur, width, rows, 1, 1, sub_top, frame_rows, weight, 0, 0);
  write_dispatch(buffer, false, "weightY", -1, groups, blur, count);
  write_dispatch(buffer, false, "lifted", (int32_t)lift, groups, plain,
                 base_count);
  blur_words(blur, width, rows, 3, 0, sub_top, frame_rows, colour, 0, 0);
  write_dispatch(buffer, false, "colourX", -1, groups, blur, count);
  blur_words(blur, width, rows, 3, 1, sub_top, frame_rows, colour, 0, 0);
  write_dispatch(buffer, false, "colourY", -1, groups, blur, count);
  const uint32_t out_groups[3] = {(out_words + OUT_GROUP - 1) / OUT_GROUP, 1,
                                  1};
  write_dispatch(buffer, false, "out", -1, out_groups, plain, base_count);
  ft_append_text(buffer, "]}");
}

/* one row of tiles (number row) onto buffer */
static void write_tile_row(const frame_plan* plan, ft_text_buffer* buffer,
                           uint32_t row, uint32_t row_count) {
  uint32_t frame_rows = plan->rows;
  uint32_t row_samples = plan->columns * COLOURS;
  uint32_t tile_top = row * QX_DUST_TILE;
  uint32_t tile_bottom = smallest(frame_rows, tile_top + QX_DUST_TILE);
  uint32_t band_top = largest((int64_t)tile_top - 2 * QX_DUST_REACH, 0);
  uint32_t band_bottom = smallest(frame_rows, tile_bottom + QX_DUST_MARGIN);
  uint64_t samples = (uint64_t)(band_bottom - band_top) * row_samples;
  /* the rows it waits for: its tiles' and their margin below */
  uint32_t ready =
    smallest(frame_rows, tile_top + QX_DUST_TILE + QX_DUST_MARGIN);
  /* the next row of tiles' band starts here */
  uint32_t keep =
    largest((int64_t)(row + 1) * QX_DUST_TILE - 2 * QX_DUST_REACH, 0);
  /* the two lifts take turns */
  uint32_t lift = row & 1;
  ft_append_format(buffer,
                   "%s{\"ready\":%lu,\"keep\":%lu,\"top\":%lu,"
                   "\"samples\":%llu,\"lift\":%lu,\"carry\":",
                   row > 0 ? "," : "", (unsigned long)ready,
                   (unsigned long)keep, (unsigned long)band_top,
                   (unsigned long long)(samples + (samples & 1)),
                   (unsigned long)lift);
  /* the lift rows above the tiles: the row above's, from its band top */
  if(tile_top > band_top) {
    uint32_t above_top =
      largest((int64_t)tile_top - QX_DUST_TILE - 2 * QX_DUST_REACH, 0);
    uint64_t pixel_bytes = (uint64_t)plan->columns * LIFT_PIXEL_BYTES;
    ft_append_format(buffer, "[%llu,%llu]",
                     (unsigned long long)((band_top - above_top) * pixel_bytes),
                     (unsigned long long)((tile_top - band_top) * pixel_bytes));
  } else {
    ft_append_text(buffer, "null");
  }
  ft_append_text(buffer, ",\"tiles\":[");
  for(uint32_t left = 0; left < plan->columns; left += QX_DUST_TILE) {
    write_tile(plan, buffer, tile_top, tile_bottom, band_top, left, lift,
               left == 0);
  }
  ft_append_text(buffer, "],\"subs\":[");
  /* the rows it finishes: from the row above's last (its reach short of
   * its bottom) to its own, but the frame's last row of tiles finishes
   * the frame */
  uint32_t first = row > 0 ? tile_top - QX_DUST_REACH : 0;
  uint32_t last =
    row + 1 == row_count ? frame_rows : tile_bottom - QX_DUST_REACH;
  for(uint32_t from = first; from < last; from += QX_DUST_SUB) {
    write_sub(plan, buffer, from, smallest(last, from + QX_DUST_SUB), band_top,
              lift, from == first);
  }
  ft_append_text(buffer, "]}");
}

/* the buffers' sizes onto buffer */
static void write_buffers(const frame_plan* plan, ft_text_buffer* buffer) {
  const qx_dust_model* network = &plan->network;
  uint64_t row_samples = (uint64_t)plan->columns * COLOURS;
  uint64_t columns = plan->columns;
  ft_append_format(
    buffer, "\"buffers\":{\"input\":%llu,\"blur\":%llu",
    (unsigned long long)buffer_bytes(
      (uint64_t)QX_DUST_PLANES * SPAN * SPAN * 4),
    (unsigned long long)buffer_bytes((uint64_t)3 * SPAN * SPAN * 4));
  const char* names[] = {"conv", "block"};
  for(int part = 0; part < 2; part++) {
    ft_append_format(buffer, ",\"%s\":[", names[part]);
    for(int k = 0; k < QX_DUST_LEVELS; k++) {
      uint64_t side = SPAN >> k;
      ft_append_format(
        buffer, "%s%llu", k > 0 ? "," : "",
        (unsigned long long)buffer_bytes(network->widths[k] * side * side * 4));
    }
    ft_append_text(buffer, "]");
  }
  ft_append_text(buffer, ",\"pool\":[");
  for(int k = 1; k < QX_DUST_LEVELS; k++) {
    uint64_t side = SPAN >> k;
    ft_append_format(buffer, "%s%llu", k > 1 ? "," : "",
                     (unsigned long long)buffer_bytes(
                       network->widths[k - 1] * side * side * 4));
  }
  ft_append_format(
    buffer,
    "],\"band\":%llu,\"lift\":%llu,\"plane\":%llu,\"planes3\":%llu,"
    "\"out\":%llu}",
    (unsigned long long)buffer_bytes(
      packed_bytes(BAND_ROWS_MOST * row_samples)),
    (unsigned long long)buffer_bytes(LIFT_ROWS * columns * LIFT_PIXEL_BYTES),
    (unsigned long long)buffer_bytes(PLANE_ROWS_MOST * columns * 4),
    (unsigned long long)buffer_bytes(3 * PLANE_ROWS_MOST * columns * 4),
    (unsigned long long)buffer_bytes(packed_bytes(QX_DUST_SUB * row_samples)));
}

/* the whole plan onto buffer */
static void write_plan(const frame_plan* plan, ft_text_buffer* buffer) {
  ft_append_text(buffer, "{");
  write_buffers(plan, buffer);
  ft_append_text(buffer, ",\"rows\":[");
  uint32_t row_count = (plan->rows + QX_DUST_TILE - 1) / QX_DUST_TILE;
  for(uint32_t row = 0; row < row_count; row++) {
    write_tile_row(plan, buffer, row, row_count);
  }
  ft_append_text(buffer, "]}");
}

char* qx_dust_plan(int32_t columns, int32_t rows, double ppi,
                   const uint32_t widths[QX_DUST_LEVELS], ft_err* error) {
  if(qx_dust_plan_check(columns, rows, ppi, error) != 0) return NULL;
  frame_plan plan;
  memset(&plan, 0, sizeof plan);
  /* safe: qx_dust_plan_check took them, both at least 64 */
  plan.columns = (uint32_t)columns;
  plan.rows = (uint32_t)rows;
  /* the page's: the double rounded once to a float32 */
  float scale = (float)(log2(SCALE_PPI / ppi) / SCALE_HALVINGS);
  /* the float's four bytes as a u32: copied, not converted */
  memcpy(&plan.scale_bits, &scale, sizeof scale);
  qx_dust_model_place(widths, &plan.network);
  qx_dust_blur_taps(plan.taps);
  for(int32_t r = 0; r < 3; r++) plan.ellipse[r] = qx_dust_ellipse(r);
  /* written twice: once to count the bytes, once into a text that size */
  ft_text_buffer count = {NULL, 0, 0};
  write_plan(&plan, &count);
  char* text = malloc(count.length + 1);
  if(text == NULL) {
    ft_fail(error, "out of memory");
    return NULL;
  }
  ft_text_buffer fill = {text, count.length + 1, 0};
  write_plan(&plan, &fill);
  return text;
}
