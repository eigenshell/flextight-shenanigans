/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_motor_positions.h"

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_format.h"

#define SLOT_COUNT FT_MOTOR_POSITIONS_SLOT_COUNT
#define INFO_COUNT FT_MOTOR_POSITIONS_INFO_COUNT
#define INFO_LENGTH_MAX FT_MOTOR_POSITIONS_INFO_MAX_CHARACTERS
#define FIRST_PRINTABLE_CHARACTER ' '
#define LAST_PRINTABLE_CHARACTER '~'
#define STANDS_IN_FOR_UNPRINTABLE_CHARACTER '?'
#define SCANNER_ID_INFO_INDEX 5
#define WHOLE_NUMBER_MAX_DIGITS 10
#define FLEXCOLOR_PIXEL_PITCH_CM 0.0009
#define CM_PER_INCH 2.54
#define SCALE_OFF_ITS_DRUM_VALUE_MAX 0.10
#define SCALE_STEP_CHECKED_PPI 100.0

typedef ft_motor_positions_column slot_column;
#define COLUMN_CCD FT_MOTOR_POSITIONS_CCD
#define COLUMN_OPTIC FT_MOTOR_POSITIONS_OPTIC
#define COLUMN_DRUM FT_MOTOR_POSITIONS_DRUM
#define COLUMN_COUNT FT_MOTOR_POSITIONS_COLUMN_COUNT

static const char* const COLUMN_NAMES[COLUMN_COUNT] = {"CCD", "OPTIC", "DRUM"};

static const uint32_t FOCUS_POINT_SLOTS_PIVOT_SECOND[] = {3, 16, 7, 18};
#define FOCUS_POINT_COUNT 4
static const double FLEXCOLOR_FOCUS_POINT_SCALES_PPI[FOCUS_POINT_COUNT] = {
  5760, 2800, 1440, 960};
#define FLEXCOLOR_DRUM_PER_PPI 100
#define FOCUS_POINT_CCD_MIN_STEPS 50000
#define FOCUS_POINT_LENS_MIN_STEPS 208000

static const int32_t
  FLEXCOLOR_DEFAULT_SLOTS_FOR_MODEL_MASK_000C[SLOT_COUNT][COLUMN_COUNT] = {
    [1] = {461200, 875800, 25800},
    [2] = {399600, 655700, 25800},
    [3] = {299500, 1000000, 576000},
    [4] = {60000, 218000, 18000},
    [5] = {399600, 655700, 25800},
    [6] = {316000, 530000, 25800},
    [7] = {316000, 530000, 144000},
    [8] = {299500, 1000000, 43000},
    [15] = {0, 0, 4000},
    [16] = {466000, 834000, 280000},
    [18] = {60000, 218000, 96000},
};

#define VDS_PREFIX "VDS "
#define VDS_EXPORT_LINE "VDS export 1"
#define VDS_LINE_CONTINUES_MARK '+'
#define VDS_PAYLOAD_MAX_CHARACTERS 200
#define ESCAPE_CHARACTER '%'
#define ESCAPED_CHARACTER_LENGTH 3
#define SLOTS_AND_INFO_LINES_MAX_BYTES 2048
#define VDS_BYTES_PER_CARRIED_BYTE_AT_MOST 20

typedef enum carried_text_kind {
  CARRIED_FOCUS_TXT,
  CARRIED_FOCUSMAP,
  CARRIED_TEXT_KIND_COUNT
} carried_text_kind;

static const char* const CARRIED_TEXT_NAMES[CARRIED_TEXT_KIND_COUNT] = {
  "focus.txt", "focusmap"};

typedef struct text_sink {
  char* text;
  size_t capacity;
  size_t length;
} text_sink;

typedef struct motor_positions_file {
  int64_t slot_values[SLOT_COUNT][COLUMN_COUNT];
  bool has_slot_value[SLOT_COUNT][COLUMN_COUNT];
  bool has_info[INFO_COUNT];
  char info[INFO_COUNT][INFO_LENGTH_MAX + 1];
  bool is_vds_export;
  bool has_vds_text_lines;
  text_sink carried[CARRIED_TEXT_KIND_COUNT];
} motor_positions_file;

typedef struct text_span {
  const char* start;
  size_t length;
} text_span;

typedef enum key_kind { KEY_NOT_OURS, KEY_SLOT, KEY_INFO } key_kind;

typedef struct key {
  key_kind kind;
  slot_column column;
  uint32_t index;
} key;

typedef struct flexcolor_lens_constants {
  float k0;
  float k1;
  float k2;
  float k3;
} flexcolor_lens_constants;

static const char* find_character_or_null(const char* text, size_t length_bytes,
                                          char wanted) {
  for(size_t position = 0; position < length_bytes; position++) {
    if(text[position] == wanted) return text + position;
  }
  return NULL;
}

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static bool starts_with(text_span span, const char* prefix) {
  size_t prefix_length = strlen(prefix);
  return span.length >= prefix_length &&
         memcmp(span.start, prefix, prefix_length) == 0;
}

static bool read_index_or_false(text_span digits, uint32_t index_limit,
                                uint32_t* index) {
  if(digits.length < 1 || digits.length > 2) return false;
  uint32_t value = 0;
  for(size_t position = 0; position < digits.length; position++) {
    if(is_digit(digits.start[position]) == false) return false;
    value = value * 10 + (uint32_t)(digits.start[position] - '0');
  }
  if(digits.length == 2 && digits.start[0] == '0') return false;
  if(value >= index_limit) return false;
  *index = value;
  return true;
}

static text_span after_prefix(text_span span, const char* prefix) {
  size_t prefix_length = strlen(prefix);
  text_span rest = {span.start + prefix_length, span.length - prefix_length};
  return rest;
}

static key classify_key(text_span name) {
  key found = {KEY_NOT_OURS, COLUMN_CCD, 0};
  for(uint32_t column = 0; column < COLUMN_COUNT; column++) {
    if(starts_with(name, COLUMN_NAMES[column]) == false) continue;
    text_span digits = after_prefix(name, COLUMN_NAMES[column]);
    if(read_index_or_false(digits, SLOT_COUNT, &found.index)) {
      found.kind = KEY_SLOT;
      found.column = (slot_column)column;
    }
    return found;
  }
  if(starts_with(name, "INFO") &&
     read_index_or_false(after_prefix(name, "INFO"), INFO_COUNT,
                         &found.index)) {
    found.kind = KEY_INFO;
  }
  return found;
}

static bool read_whole_number_or_false(text_span text, int64_t* value) {
  size_t position = 0;
  bool is_negative = text.length > 0 && text.start[0] == '-';
  if(is_negative) position = 1;
  size_t digit_count = text.length - position;
  if(digit_count < 1 || digit_count > WHOLE_NUMBER_MAX_DIGITS) return false;
  int64_t magnitude = 0;
  for(; position < text.length; position++) {
    if(is_digit(text.start[position]) == false) return false;
    magnitude = magnitude * 10 + (text.start[position] - '0');
  }
  *value = is_negative ? -magnitude : magnitude;
  return true;
}

static bool is_printable(char character) {
  return character >= FIRST_PRINTABLE_CHARACTER &&
         character <= LAST_PRINTABLE_CHARACTER;
}

static void keep_info(char* info, text_span value) {
  size_t length =
    value.length < INFO_LENGTH_MAX ? value.length : INFO_LENGTH_MAX;
  for(size_t position = 0; position < length; position++) {
    char character = value.start[position];
    info[position] =
      is_printable(character) ? character : STANDS_IN_FOR_UNPRINTABLE_CHARACTER;
  }
  info[length] = '\0';
}

static int32_t read_hex_digit_or_minus1(char character) {
  if(character >= '0' && character <= '9') return character - '0';
  if(character >= 'A' && character <= 'F') return character - 'A' + 10;
  return -1;
}

static bool append_to_sink_or_false(text_sink* sink, char character) {
  if(sink->length + 1 >= sink->capacity) return false;
  sink->text[sink->length++] = character;
  return true;
}

static int32_t carry_payload(text_sink* sink, text_span payload,
                             bool ends_a_line, const char* name,
                             uint32_t line_number, ft_err* error) {
  bool fits = true;
  for(size_t position = 0; position < payload.length && fits; position++) {
    char character = payload.start[position];
    if(character == ESCAPE_CHARACTER) {
      int32_t high = position + 2 < payload.length
                       ? read_hex_digit_or_minus1(payload.start[position + 1])
                       : -1;
      int32_t low =
        high >= 0 ? read_hex_digit_or_minus1(payload.start[position + 2]) : -1;
      if(low < 0) {
        return ft_fail(error, "motor positions file line %u: bad %% escape",
                       (unsigned)line_number);
      }
      character = (char)(high * 16 + low);
      position += ESCAPED_CHARACTER_LENGTH - 1;
    }
    fits = append_to_sink_or_false(sink, character);
  }
  if(fits && ends_a_line) fits = append_to_sink_or_false(sink, '\n');
  if(fits == false) {
    return ft_fail(error, "motor positions file: the carried %s does not fit",
                   name);
  }
  return 0;
}

static int32_t read_vds_line(motor_positions_file* file, text_span line,
                             uint32_t line_number, ft_err* error) {
  if(line.length == strlen(VDS_EXPORT_LINE) &&
     memcmp(line.start, VDS_EXPORT_LINE, line.length) == 0) {
    file->is_vds_export = true;
    return 0;
  }
  text_span rest = after_prefix(line, VDS_PREFIX);
  for(uint32_t kind = 0; kind < CARRIED_TEXT_KIND_COUNT; kind++) {
    const char* name = CARRIED_TEXT_NAMES[kind];
    if(starts_with(rest, name) == false) continue;
    text_span after_name = after_prefix(rest, name);
    bool continues =
      after_name.length > 0 && after_name.start[0] == VDS_LINE_CONTINUES_MARK;
    if(continues) after_name = after_prefix(after_name, "+");
    if(after_name.length > 0 && after_name.start[0] != ' ') continue;
    text_span payload =
      after_name.length > 0 ? after_prefix(after_name, " ") : after_name;
    file->has_vds_text_lines = true;
    return carry_payload(&file->carried[kind], payload, continues == false,
                         name, line_number, error);
  }
  return ft_fail(error, "motor positions file line %u: unknown VDS line",
                 (unsigned)line_number);
}

static int32_t read_line(motor_positions_file* file, text_span line,
                         uint32_t line_number, ft_err* error) {
  if(starts_with(line, VDS_PREFIX)) {
    return read_vds_line(file, line, line_number, error);
  }
  const char* equals = find_character_or_null(line.start, line.length, '=');
  if(equals == NULL) return 0;
  text_span name = {line.start, (size_t)(equals - line.start)};
  text_span value = {equals + 1, line.length - name.length - 1};
  key found = classify_key(name);
  switch(found.kind) {
    case KEY_NOT_OURS:
      return 0;
    case KEY_INFO:
      if(file->has_info[found.index]) {
        return ft_fail(error, "motor positions file line %u: INFO%u twice",
                       (unsigned)line_number, (unsigned)found.index);
      }
      file->has_info[found.index] = true;
      keep_info(file->info[found.index], value);
      return 0;
    case KEY_SLOT:
      break;
  }
  const char* column_name = COLUMN_NAMES[found.column];
  if(file->has_slot_value[found.index][found.column]) {
    return ft_fail(error, "motor positions file line %u: %s%u twice",
                   (unsigned)line_number, column_name, (unsigned)found.index);
  }
  int64_t number;
  if(read_whole_number_or_false(value, &number) == false) {
    return ft_fail(error,
                   "motor positions file line %u: %s%u is not a whole number",
                   (unsigned)line_number, column_name, (unsigned)found.index);
  }
  if(number < INT32_MIN || number > INT32_MAX) {
    return ft_fail(error,
                   "motor positions file line %u: %s%u does not fit 32 bits",
                   (unsigned)line_number, column_name, (unsigned)found.index);
  }
  file->slot_values[found.index][found.column] = number;
  file->has_slot_value[found.index][found.column] = true;
  return 0;
}

static text_span without_carriage_return(text_span line) {
  if(line.length > 0 && line.start[line.length - 1] == '\r') line.length--;
  return line;
}

static int32_t read_file(motor_positions_file* file, const char* text,
                         size_t length_bytes, ft_err* error) {
  size_t position = 0;
  uint32_t line_number = 0;
  while(position < length_bytes) {
    const char* line_start = text + position;
    const char* newline =
      find_character_or_null(line_start, length_bytes - position, '\n');
    size_t line_length = newline != NULL ? (size_t)(newline - line_start)
                                         : length_bytes - position;
    position += line_length + (newline != NULL ? 1 : 0);
    line_number++;
    text_span line = {line_start, line_length};
    if(read_line(file, without_carriage_return(line), line_number, error) !=
       0) {
      return -1;
    }
  }
  return 0;
}

static bool is_focus_point_plausible(int64_t ccd_steps, int64_t lens_steps) {
  return ccd_steps >= FOCUS_POINT_CCD_MIN_STEPS &&
         ccd_steps <= FT_SCAN_CCD_MAX_STEPS &&
         lens_steps >= FOCUS_POINT_LENS_MIN_STEPS &&
         lens_steps <= FT_SCAN_LENS_MAX_STEPS &&
         lens_steps - ccd_steps >= FT_SCAN_GAP_MIN_STEPS;
}

static int32_t check_focus_points(const motor_positions_file* file,
                                  ft_err* error) {
  for(uint32_t point = 0; point < FOCUS_POINT_COUNT; point++) {
    uint32_t slot = FOCUS_POINT_SLOTS_PIVOT_SECOND[point];
    for(uint32_t column = COLUMN_CCD; column <= COLUMN_OPTIC; column++) {
      if(file->has_slot_value[slot][column] == false) {
        return ft_fail(error, "motor positions file: focus point %u has no %s",
                       (unsigned)slot, COLUMN_NAMES[column]);
      }
    }
    int64_t ccd_steps = file->slot_values[slot][COLUMN_CCD];
    int64_t lens_steps = file->slot_values[slot][COLUMN_OPTIC];
    if(is_focus_point_plausible(ccd_steps, lens_steps) == false) {
      return ft_fail(error,
                     "motor positions file: focus point %u (CCD %lld, "
                     "OPTIC %lld) is outside the safe motor range",
                     (unsigned)slot, (long long)ccd_steps,
                     (long long)lens_steps);
    }
  }
  return 0;
}

static flexcolor_lens_constants solve_flexcolor_lens_through_focus_points(
  const motor_positions_file* file) {
  float ccd[FOCUS_POINT_COUNT];
  float lens[FOCUS_POINT_COUNT];
  for(uint32_t point = 0; point < FOCUS_POINT_COUNT; point++) {
    uint32_t slot = FOCUS_POINT_SLOTS_PIVOT_SECOND[point];
    ccd[point] = (float)file->slot_values[slot][COLUMN_CCD];
    lens[point] = (float)file->slot_values[slot][COLUMN_OPTIC];
  }
  float pivot_lens = lens[1];
  float pivot_ccd = ccd[1];
  float pivot_lens_squared = pivot_lens * pivot_lens;
  float pivot_lens_times_ccd = pivot_lens * pivot_ccd;

  float first_ccd_gap = pivot_ccd - ccd[0];
  float first_lens_slope = (pivot_lens - lens[0]) / first_ccd_gap;
  float first_square_slope =
    (pivot_lens_squared - lens[0] * lens[0]) / first_ccd_gap;
  float first_product_slope =
    (pivot_lens_times_ccd - lens[0] * ccd[0]) / first_ccd_gap;

  float last_ccd_gap = pivot_ccd - ccd[3];
  float last_lens_slope = (pivot_lens - lens[3]) / last_ccd_gap;

  float third_ccd_gap = pivot_ccd - ccd[2];
  float third_lens_rest =
    (pivot_lens - lens[2]) - first_lens_slope * third_ccd_gap;
  float product_term = ((pivot_lens_times_ccd - lens[2] * ccd[2]) -
                        third_ccd_gap * first_product_slope) /
                       third_lens_rest;
  float square_term = ((pivot_lens_squared - lens[2] * lens[2]) -
                       first_square_slope * third_ccd_gap) /
                      third_lens_rest;
  float square_rest = first_square_slope - first_lens_slope * square_term;
  float product_rest = first_product_slope - first_lens_slope * product_term;

  float step_ratio =
    (((pivot_lens_times_ccd - lens[3] * ccd[3]) / last_ccd_gap -
      last_lens_slope * product_term) -
     product_rest) /
    (((pivot_lens_squared - lens[3] * lens[3]) / last_ccd_gap -
      last_lens_slope * square_term) -
     square_rest);
  float lens_offset = square_rest * step_ratio - product_rest;

  float inverse_square_of_lens_step =
    ((((pivot_lens * (square_term - product_term / step_ratio) -
        pivot_lens * pivot_lens) +
       pivot_ccd * (square_rest - product_rest / step_ratio) +
       pivot_lens_times_ccd / step_ratio +
       lens_offset * lens_offset +
       square_term * step_ratio * square_rest) -
      square_rest * product_term) -
     square_term * product_rest) +
    (product_term * product_rest) / step_ratio;

  flexcolor_lens_constants constants;
  constants.k3 = (float)(1.0 / sqrt((double)inverse_square_of_lens_step));
  constants.k2 = constants.k3 / step_ratio;
  constants.k1 = 1.0f - lens_offset * constants.k3;
  constants.k0 =
    2.0f - constants.k3 * ((lens_offset + lens_offset + square_term) -
                           product_term / step_ratio);
  return constants;
}

static bool is_positive_and_finite(double value) {
  return isfinite(value) && value > 0;
}

static bool has_whole_slot(const motor_positions_file* file, uint32_t slot) {
  return file->has_slot_value[slot][COLUMN_CCD] &&
         file->has_slot_value[slot][COLUMN_OPTIC] &&
         file->has_slot_value[slot][COLUMN_DRUM];
}

static size_t write_kept_slots_and_info(const motor_positions_file* file,
                                        char* focus_txt, size_t capacity) {
  size_t length = 0;
  for(uint32_t slot = 0; slot < SLOT_COUNT; slot++) {
    if(has_whole_slot(file, slot) == false) continue;
    const int64_t* values = file->slot_values[slot];
    length += ft_format(focus_txt + length, capacity - length,
                        "slot = %u %ld %ld %ld\n", (unsigned)slot,
                        (long)values[COLUMN_CCD], (long)values[COLUMN_OPTIC],
                        (long)values[COLUMN_DRUM]);
    if(length >= capacity) return length;
  }
  for(uint32_t index = 0; index < INFO_COUNT; index++) {
    if(file->has_info[index] == false) continue;
    const char* info = file->info[index];
    length +=
      ft_format(focus_txt + length, capacity - length, "info = %u%s%s\n",
                (unsigned)index, info[0] != '\0' ? " " : "", info);
    if(length >= capacity) return length;
  }
  return length;
}

static int32_t write_focus_txt(const flexcolor_lens_constants* constants,
                               const motor_positions_file* file,
                               const char* source,
                               const char* scanner_id_or_empty, char* focus_txt,
                               size_t capacity, size_t* length_bytes,
                               ft_err* error) {
  double focal_length_steps = 1.0 / (double)constants->k3;
  double ccd_focal_length_steps = 1.0 / (double)constants->k2;
  double film_steps = (double)constants->k1 / (double)constants->k3;
  double image_distance_offset_steps =
    (double)constants->k0 / (double)constants->k2 - film_steps;
  double pixel_pitch_inches = FLEXCOLOR_PIXEL_PITCH_CM / CM_PER_INCH;
  if(is_positive_and_finite(focal_length_steps) == false ||
     is_positive_and_finite(ccd_focal_length_steps) == false ||
     is_positive_and_finite(film_steps) == false ||
     isfinite(image_distance_offset_steps) == false) {
    return ft_fail(error, "motor positions file: the focus points fit no lens");
  }
  size_t length =
    ft_format(focus_txt, capacity,
              "# %s%s%s\n"
              "film = %.17g\nw = %.17g\nfl = %.17g\n"
              "flc = %.17g\np = %.17g\n",
              source, scanner_id_or_empty[0] == '\0' ? "" : " ",
              scanner_id_or_empty, film_steps, image_distance_offset_steps,
              focal_length_steps, ccd_focal_length_steps, pixel_pitch_inches);
  if(length < capacity) {
    length +=
      write_kept_slots_and_info(file, focus_txt + length, capacity - length);
  }
  if(length >= capacity) {
    return ft_fail(error, "motor positions file: focus.txt does not fit");
  }
  *length_bytes = length;
  return 0;
}

static void end_sink(text_sink* sink) {
  if(sink->capacity > 0) sink->text[sink->length] = '\0';
}

int32_t ft_import_motor_positions(const char* motor_positions_file_text,
                                  size_t file_length_bytes,
                                  ft_motor_positions_import* import,
                                  char* carried_focusmap_text,
                                  size_t carried_focusmap_capacity,
                                  ft_err* error) {
  motor_positions_file file;
  memset(&file, 0, sizeof file);
  ft_motor_positions_import imported;
  memset(&imported, 0, sizeof imported);
  text_sink focus_txt = {imported.focus_txt, sizeof imported.focus_txt, 0};
  text_sink focusmap = {carried_focusmap_text, carried_focusmap_capacity, 0};
  file.carried[CARRIED_FOCUS_TXT] = focus_txt;
  file.carried[CARRIED_FOCUSMAP] = focusmap;
  int32_t read =
    read_file(&file, motor_positions_file_text, file_length_bytes, error);
  end_sink(&file.carried[CARRIED_FOCUSMAP]);
  if(read != 0) return -1;
  memcpy(imported.scanner_id_or_empty, file.info[SCANNER_ID_INFO_INDEX],
         sizeof imported.scanner_id_or_empty);
  if(file.is_vds_export) {
    end_sink(&file.carried[CARRIED_FOCUS_TXT]);
    imported.carries_focusmap = true;
    *import = imported;
    return 0;
  }
  if(file.has_vds_text_lines) {
    return ft_fail(
      error, "motor positions file: VDS lines without \"" VDS_EXPORT_LINE "\"");
  }
  if(carried_focusmap_capacity > 0) carried_focusmap_text[0] = '\0';
  if(check_focus_points(&file, error) != 0) return -1;
  flexcolor_lens_constants constants =
    solve_flexcolor_lens_through_focus_points(&file);
  size_t length;
  if(write_focus_txt(&constants, &file, "motor positions file",
                     file.info[SCANNER_ID_INFO_INDEX], imported.focus_txt,
                     sizeof imported.focus_txt, &length, error) != 0) {
    return -1;
  }
  *import = imported;
  return 0;
}

static double find_scale_of_point_ppi(const flexcolor_lens_constants* constants,
                                      int64_t lens_steps) {
  double object_distance_less_one_focal_length =
    (double)constants->k1 - (double)constants->k3 * (double)lens_steps - 1.0;
  return CM_PER_INCH /
         (FLEXCOLOR_PIXEL_PITCH_CM * object_distance_less_one_focal_length);
}

static int32_t check_points_against_their_scales(
  const flexcolor_lens_constants* constants, const motor_positions_file* file,
  ft_err* error) {
  for(uint32_t point = 0; point < FOCUS_POINT_COUNT; point++) {
    uint32_t slot = FOCUS_POINT_SLOTS_PIVOT_SECOND[point];
    const int64_t* steps = file->slot_values[slot];
    double stored_ppi = (double)steps[COLUMN_DRUM] / FLEXCOLOR_DRUM_PER_PPI;
    double fitted_ppi = find_scale_of_point_ppi(constants, steps[COLUMN_OPTIC]);
    bool agree = fabs(fitted_ppi - stored_ppi) <=
                 stored_ppi * SCALE_OFF_ITS_DRUM_VALUE_MAX;
    if(agree == false) {
      return ft_fail(error,
                     "motor positions file: focus point %u is stored for %.0f "
                     "ppi and does not fit the others there",
                     (unsigned)slot, stored_ppi);
    }
  }
  return 0;
}

static int32_t check_every_scale_is_safe(const char* focus_txt, size_t length,
                                         ft_err* error) {
  ft_lens lens;
  if(ft_parse_lens(&lens, focus_txt, length, error) != 0) return -1;
  for(double scale_ppi = FT_CURVE_TRUSTED_MIN_SCALE_PPI;
      scale_ppi <= FT_SCALE_MAX_PPI; scale_ppi += SCALE_STEP_CHECKED_PPI) {
    int64_t ccd_steps;
    int64_t lens_steps;
    if(ft_find_optics_positions(&lens, scale_ppi, &ccd_steps, &lens_steps) !=
         0 ||
       ft_are_positions_safe(ccd_steps, lens_steps) == false) {
      return ft_fail(error,
                     "motor positions file: the curve leaves the safe motor "
                     "range at %.0f ppi",
                     scale_ppi);
    }
  }
  return 0;
}

int32_t ft_make_focus_txt_of_motor_positions_page(
  const ft_motor_positions_page* page, char* focus_txt, size_t capacity,
  size_t* length_bytes, ft_err* error) {
  motor_positions_file file;
  memset(&file, 0, sizeof file);
  for(uint32_t slot = 0; slot < SLOT_COUNT; slot++) {
    for(uint32_t column = 0; column < COLUMN_COUNT; column++) {
      file.slot_values[slot][column] =
        page->slot_ccd_optic_drum_steps[slot][column];
      file.has_slot_value[slot][column] = page->has_slot[slot];
    }
  }
  if(check_focus_points(&file, error) != 0) return -1;
  flexcolor_lens_constants constants =
    solve_flexcolor_lens_through_focus_points(&file);
  if(check_points_against_their_scales(&constants, &file, error) != 0) {
    return -1;
  }
  if(write_focus_txt(&constants, &file, "motor positions in scanner",
                     page->scanner_id, focus_txt, capacity, length_bytes,
                     error) != 0) {
    return -1;
  }
  return check_every_scale_is_safe(focus_txt, *length_bytes, error);
}

typedef struct text_writer {
  char* text;
  size_t capacity;
  size_t length;
} text_writer;

static bool has_room(const text_writer* writer) {
  return writer->length < writer->capacity;
}

#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
static void write_text(text_writer* writer, const char* format, ...) {
  if(has_room(writer) == false) return;
  va_list values;
  va_start(values, format);
  writer->length +=
    ft_format_list(writer->text + writer->length,
                   writer->capacity - writer->length, format, values);
  va_end(values);
}

static bool needs_escape(char character, char previous_or_space) {
  return character == ESCAPE_CHARACTER ||
         is_printable(character) == false ||
         (character == '=' && is_digit(previous_or_space));
}

typedef struct vds_chunk {
  char payload[VDS_PAYLOAD_MAX_CHARACTERS + ESCAPED_CHARACTER_LENGTH * 2];
  size_t length;
} vds_chunk;

static void write_vds_chunk(text_writer* writer, const char* name,
                            vds_chunk* chunk, bool ends_a_line) {
  if(chunk->length > 0 && chunk->payload[chunk->length - 1] == ' ') {
    chunk->length--;
    chunk->length +=
      ft_format(chunk->payload + chunk->length,
                sizeof chunk->payload - chunk->length, "%%%02X", (unsigned)' ');
  }
  write_text(writer, VDS_PREFIX "%s%s%s%.*s\n", name, ends_a_line ? "" : "+",
             chunk->length > 0 ? " " : "", (int)chunk->length, chunk->payload);
  chunk->length = 0;
}

static void write_vds_lines(text_writer* writer, const char* name,
                            const char* text, size_t length_bytes) {
  vds_chunk chunk;
  chunk.length = 0;
  for(size_t position = 0; position < length_bytes; position++) {
    char character = text[position];
    if(character == '\n') {
      write_vds_chunk(writer, name, &chunk, true);
      continue;
    }
    if(chunk.length + ESCAPED_CHARACTER_LENGTH > VDS_PAYLOAD_MAX_CHARACTERS) {
      write_vds_chunk(writer, name, &chunk, false);
    }
    char previous = chunk.length > 0 ? chunk.payload[chunk.length - 1] : ' ';
    if(needs_escape(character, previous)) {
      chunk.length += ft_format(chunk.payload + chunk.length,
                                sizeof chunk.payload - chunk.length, "%%%02X",
                                (unsigned)(unsigned char)character);
    } else {
      chunk.payload[chunk.length++] = character;
    }
  }
  if(chunk.length > 0) write_vds_chunk(writer, name, &chunk, false);
}

size_t ft_motor_positions_export_capacity(size_t focus_txt_length_bytes,
                                          size_t focusmap_length_bytes) {
  return SLOTS_AND_INFO_LINES_MAX_BYTES +
         VDS_BYTES_PER_CARRIED_BYTE_AT_MOST *
           (focus_txt_length_bytes + focusmap_length_bytes) +
         1;
}

static int32_t find_slots(const ft_lens* lens,
                          const ft_kept_motor_positions* kept,
                          int64_t slots[SLOT_COUNT][COLUMN_COUNT],
                          ft_err* error) {
  for(uint32_t slot = 0; slot < SLOT_COUNT; slot++) {
    for(uint32_t column = 0; column < COLUMN_COUNT; column++) {
      slots[slot][column] =
        kept->has_slot[slot]
          ? kept->slot_ccd_optic_drum_steps[slot][column]
          : FLEXCOLOR_DEFAULT_SLOTS_FOR_MODEL_MASK_000C[slot][column];
    }
  }
  for(uint32_t point = 0; point < FOCUS_POINT_COUNT; point++) {
    uint32_t slot = FOCUS_POINT_SLOTS_PIVOT_SECOND[point];
    double scale_ppi = FLEXCOLOR_FOCUS_POINT_SCALES_PPI[point];
    if(ft_find_optics_positions_at_any_scale(lens, scale_ppi,
                                             &slots[slot][COLUMN_CCD],
                                             &slots[slot][COLUMN_OPTIC]) != 0) {
      return ft_fail(error,
                     "motor positions export: the focus curve has no "
                     "position at %.0f ppi",
                     scale_ppi);
    }
    slots[slot][COLUMN_DRUM] = (int64_t)scale_ppi * FLEXCOLOR_DRUM_PER_PPI;
  }
  return 0;
}

static int32_t find_info(const ft_motor_positions_export_input* input,
                         const ft_kept_motor_positions* kept,
                         char info[INFO_COUNT][INFO_LENGTH_MAX + 1],
                         ft_err* error) {
  memset(info, 0, INFO_COUNT * (INFO_LENGTH_MAX + 1));
  size_t id_length = input->scanner_id_length_bytes < INFO_LENGTH_MAX
                       ? input->scanner_id_length_bytes
                       : INFO_LENGTH_MAX;
  for(size_t position = 0; position < id_length; position++) {
    if(is_printable(input->scanner_id_or_empty[position]) == false) {
      return ft_fail(error,
                     "motor positions export: the scanner ID is not "
                     "printable text");
    }
  }
  for(uint32_t index = 0; index < INFO_COUNT; index++) {
    if(kept->has_info[index]) {
      memcpy(info[index], kept->info[index], sizeof kept->info[index]);
    }
  }
  if(id_length > 0) {
    memset(info[SCANNER_ID_INFO_INDEX], 0, sizeof info[SCANNER_ID_INFO_INDEX]);
    memcpy(info[SCANNER_ID_INFO_INDEX], input->scanner_id_or_empty, id_length);
  }
  return 0;
}

int32_t ft_export_motor_positions(const ft_motor_positions_export_input* input,
                                  char* file_text, size_t capacity,
                                  ft_motor_positions_export* exported,
                                  ft_err* error) {
  ft_lens lens = ft_lens_default;
  ft_kept_motor_positions kept;
  memset(&kept, 0, sizeof kept);
  if(input->focus_txt_length_bytes > 0 &&
     ft_parse_lens_and_kept_motor_positions(&lens, &kept, input->focus_txt,
                                            input->focus_txt_length_bytes,
                                            error) != 0) {
    return -1;
  }
  int64_t slots[SLOT_COUNT][COLUMN_COUNT];
  if(find_slots(&lens, &kept, slots, error) != 0) return -1;
  char info[INFO_COUNT][INFO_LENGTH_MAX + 1];
  if(find_info(input, &kept, info, error) != 0) return -1;

  text_writer writer = {file_text, capacity, 0};
  if(capacity > 0) file_text[0] = '\0';
  for(uint32_t slot = 0; slot < SLOT_COUNT; slot++) {
    for(uint32_t column = 0; column < COLUMN_COUNT; column++) {
      write_text(&writer, "%s%u=%ld\n", COLUMN_NAMES[column], (unsigned)slot,
                 (long)slots[slot][column]);
    }
  }
  for(uint32_t index = 0; index < INFO_COUNT; index++) {
    write_text(&writer, "INFO%u=%s\n", (unsigned)index, info[index]);
  }
  write_text(&writer, "\n" VDS_EXPORT_LINE "\n");
  write_vds_lines(&writer, CARRIED_TEXT_NAMES[CARRIED_FOCUS_TXT],
                  input->focus_txt, input->focus_txt_length_bytes);
  write_vds_lines(&writer, CARRIED_TEXT_NAMES[CARRIED_FOCUSMAP],
                  input->focusmap_text, input->focusmap_length_bytes);
  if(has_room(&writer) == false) {
    return ft_fail(error, "motor positions export: the file does not fit");
  }
  exported->file_length_bytes = writer.length;
  memcpy(exported->scanner_id_or_empty, info[SCANNER_ID_INFO_INDEX],
         sizeof exported->scanner_id_or_empty);
  return 0;
}
