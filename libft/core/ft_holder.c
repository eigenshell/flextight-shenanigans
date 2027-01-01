/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_holder.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft_focus.h"
#include "ft_format.h"
#include "ft_geom.h"

#define FILE_NAME_SUFFIX ".json"
#define FILE_NAME_SUFFIX_LENGTH 5
#define PREVIEW_BIN 12
#define ALONG_FLOOR_MM 32.0
#define ALONG_CEILING_MM FT_DRUM_TRAVEL_MM
#define NUMBER_DIGITS_MAX 15
#define MM_PER_INCH 25.4
#define UM_PER_MM 1000.0
#define SCAN_MIN_SCALE_PPI 1500.0
#define WIDTH_STEP_MM 0.1
#define KEY_MAX 24

typedef struct holder_entry {
  const uint8_t* bytes;
  size_t length;
  bool is_valid;
  ft_holder holder_with_only_its_id_when_invalid;
} holder_entry;

static holder_entry registry[FT_HOLDER_COUNT_MAX];
static uint32_t registry_count;

static bool is_id_character(char c) {
  return (c >= 'A' && c <= 'Z') ||
         (c >= 'a' && c <= 'z') ||
         (c >= '0' && c <= '9') ||
         c == '.' ||
         c == '_' ||
         c == '-';
}

static bool is_holder_id(const char* text, size_t length) {
  if(length == 0 || length >= FT_HOLDER_ID_MAX) return false;
  for(size_t index = 0; index < length; index++) {
    if(!is_id_character(text[index])) return false;
  }
  return true;
}

bool ft_is_holder_file_name(const char* name) {
  if(name == NULL) return false;
  size_t length = strlen(name);
  if(length <= FILE_NAME_SUFFIX_LENGTH) return false;
  size_t id_length = length - FILE_NAME_SUFFIX_LENGTH;
  if(strcmp(name + id_length, FILE_NAME_SUFFIX) != 0) return false;
  if(name[0] == '.') return false;
  return is_holder_id(name, id_length);
}

typedef enum value_kind { VALUE_NONE, VALUE_STRING, VALUE_NUMBER } value_kind;

typedef struct field_value {
  value_kind kind;
  char text[FT_HOLDER_LABEL_MAX];
  bool is_text_too_long;
  double number;
} field_value;

enum { FIELD_LABEL, FIELD_PPI, FIELD_END_MM, FIELD_WIDTH_MM, FIELD_COUNT };

static const char* const FIELD_NAMES[FIELD_COUNT] = {"label", "ppi", "end_mm",
                                                     "width_mm"};

typedef struct cursor {
  const char* at;
  const char* end;
} cursor;

static void skip_space(cursor* c) {
  while(c->at < c->end &&
        (*c->at == ' ' || *c->at == '\t' || *c->at == '\n' || *c->at == '\r')) {
    c->at++;
  }
}

static bool take(cursor* c, char expected) {
  skip_space(c);
  if(c->at >= c->end || *c->at != expected) return false;
  c->at++;
  return true;
}

static bool read_string(cursor* c, char* text, size_t capacity,
                        bool* is_too_long) {
  size_t length = 0;
  *is_too_long = false;
  if(!take(c, '"')) return false;
  while(c->at < c->end && *c->at != '"') {
    char character = *c->at++;
    if((unsigned char)character < 0x20) return false;
    if(character == '\\') {
      if(c->at >= c->end) return false;
      character = *c->at++;
      if(character != '"' && character != '\\' && character != '/') {
        return false;
      }
    }
    if(length + 1 < capacity) {
      text[length++] = character;
    } else {
      *is_too_long = true;
    }
  }
  if(c->at >= c->end) return false;
  c->at++;
  text[length] = 0;
  return true;
}

static bool read_number(cursor* c, double* value) {
  skip_space(c);
  uint64_t mantissa = 0;
  uint32_t digits = 0;
  uint32_t fraction_digits = 0;
  bool is_in_fraction = false;
  while(c->at < c->end) {
    char character = *c->at;
    if(character == '.' && !is_in_fraction && digits > 0) {
      is_in_fraction = true;
      c->at++;
      if(c->at >= c->end || *c->at < '0' || *c->at > '9') return false;
      continue;
    }
    if(character < '0' || character > '9') break;
    if(digits >= NUMBER_DIGITS_MAX) return false;
    mantissa = mantissa * 10 + (uint64_t)(character - '0');
    digits++;
    if(is_in_fraction) fraction_digits++;
    c->at++;
  }
  if(digits == 0) return false;
  double scale = 1;
  for(uint32_t index = 0; index < fraction_digits; index++) scale *= 10;
  *value = (double)mantissa / scale;
  return true;
}

static int32_t find_field(const char* key) {
  for(int32_t field = 0; field < FIELD_COUNT; field++) {
    if(strcmp(key, FIELD_NAMES[field]) == 0) return field;
  }
  return -1;
}

static void refuse(char reason[FT_HOLDER_REASON_MAX], const char* id,
                   const char* what) {
  ft_format(reason, FT_HOLDER_REASON_MAX, "holder definition %s: %s", id, what);
}

static void refuse_value(char reason[FT_HOLDER_REASON_MAX], const char* id,
                         const char* field, double value, const char* what,
                         double limit) {
  ft_format(reason, FT_HOLDER_REASON_MAX, "holder definition %s: %s %g %s %g",
            id, field, value, what, limit);
}

static int32_t read_fields(const char* id, cursor* c, field_value* fields,
                           char reason[FT_HOLDER_REASON_MAX]) {
  if(!take(c, '{')) {
    refuse(reason, id, "not a JSON object");
    return -1;
  }
  skip_space(c);
  bool is_empty = c->at < c->end && *c->at == '}';
  while(!is_empty) {
    char key[KEY_MAX + 1];
    bool is_key_too_long;
    if(!read_string(c, key, sizeof key, &is_key_too_long) || !take(c, ':')) {
      refuse(reason, id, "not valid JSON");
      return -1;
    }
    int32_t field = is_key_too_long ? -1 : find_field(key);
    if(field < 0) {
      ft_format(reason, FT_HOLDER_REASON_MAX,
                "holder definition %s: unknown key %s", id, key);
      return -1;
    }
    field_value* value = &fields[field];
    if(value->kind != VALUE_NONE) {
      ft_format(reason, FT_HOLDER_REASON_MAX,
                "holder definition %s: %s given twice", id, key);
      return -1;
    }
    skip_space(c);
    bool is_string = c->at < c->end && *c->at == '"';
    bool is_read = is_string ? read_string(c, value->text, sizeof value->text,
                                           &value->is_text_too_long)
                             : read_number(c, &value->number);
    if(!is_read) {
      refuse(reason, id, "not valid JSON");
      return -1;
    }
    value->kind = is_string ? VALUE_STRING : VALUE_NUMBER;
    if(take(c, ',')) continue;
    break;
  }
  if(!is_empty && (c->at >= c->end || *c->at != '}')) {
    refuse(reason, id, "not valid JSON");
    return -1;
  }
  c->at++;
  skip_space(c);
  if(c->at != c->end) {
    refuse(reason, id, "not valid JSON");
    return -1;
  }
  return 0;
}

static int32_t check_field_kinds(const char* id, const field_value* fields,
                                 char reason[FT_HOLDER_REASON_MAX]) {
  for(int32_t field = 0; field < FIELD_COUNT; field++) {
    value_kind wanted = field == FIELD_LABEL ? VALUE_STRING : VALUE_NUMBER;
    if(fields[field].kind == VALUE_NONE) {
      ft_format(reason, FT_HOLDER_REASON_MAX,
                "holder definition %s: missing %s", id, FIELD_NAMES[field]);
      return -1;
    }
    if(fields[field].kind != wanted) {
      ft_format(reason, FT_HOLDER_REASON_MAX,
                "holder definition %s: %s is not %s", id, FIELD_NAMES[field],
                wanted == VALUE_STRING ? "a string" : "a number");
      return -1;
    }
  }
  if(fields[FIELD_LABEL].is_text_too_long) {
    refuse(reason, id, "label is too long");
    return -1;
  }
  return 0;
}

static double get_scale_ceiling_ppi(double width_mm) {
  double fits_ccd_ppi = floor(FT_CCD_PIXELS_READ * MM_PER_INCH / width_mm);
  return fits_ccd_ppi < FT_SCALE_MAX_PPI ? fits_ccd_ppi : FT_SCALE_MAX_PPI;
}

static int32_t check_ranges(const char* id, const field_value* fields,
                            char reason[FT_HOLDER_REASON_MAX]) {
  double ppi = fields[FIELD_PPI].number;
  double end_mm = fields[FIELD_END_MM].number;
  double width_mm = fields[FIELD_WIDTH_MM].number;
  double scale = ppi * PREVIEW_BIN;
  if(scale < FT_CURVE_TRUSTED_MIN_SCALE_PPI) {
    refuse_value(reason, id, "ppi", ppi, "under",
                 FT_CURVE_TRUSTED_MIN_SCALE_PPI / PREVIEW_BIN);
    return -1;
  }
  if(scale > FT_SCALE_MAX_PPI) {
    refuse_value(reason, id, "ppi", ppi, "over",
                 FT_SCALE_MAX_PPI / PREVIEW_BIN);
    return -1;
  }
  if(end_mm <= ALONG_FLOOR_MM) {
    refuse_value(reason, id, "end_mm", end_mm, "not over", ALONG_FLOOR_MM);
    return -1;
  }
  if(end_mm > ALONG_CEILING_MM) {
    refuse_value(reason, id, "end_mm", end_mm, "over", ALONG_CEILING_MM);
    return -1;
  }
  if(!(width_mm > 0)) {
    refuse_value(reason, id, "width_mm", width_mm, "not over", 0);
    return -1;
  }
  double widest_mm =
    floor(
      FT_CCD_PIXELS_READ * MM_PER_INCH / SCAN_MIN_SCALE_PPI / WIDTH_STEP_MM) *
    WIDTH_STEP_MM;
  if(width_mm > widest_mm) {
    refuse_value(reason, id, "width_mm", width_mm, "over", widest_mm);
    return -1;
  }
  double ceiling_ppi = get_scale_ceiling_ppi(width_mm);
  if(scale > ceiling_ppi) {
    refuse_value(reason, id, "preview scale", scale, "over", ceiling_ppi);
    return -1;
  }
  return 0;
}

int32_t ft_read_holder_definition(const char* id, const char* text,
                                  size_t length, ft_holder* holder,
                                  char reason[FT_HOLDER_REASON_MAX]) {
  field_value fields[FIELD_COUNT];
  memset(fields, 0, sizeof fields);
  reason[0] = 0;
  cursor c = {.at = text, .end = text + length};
  if(read_fields(id, &c, fields, reason) != 0 ||
     check_field_kinds(id, fields, reason) != 0 ||
     check_ranges(id, fields, reason) != 0) {
    return -1;
  }
  memset(holder, 0, sizeof *holder);
  ft_format(holder->id, sizeof holder->id, "%s", id);
  ft_format(holder->label, sizeof holder->label, "%s",
            fields[FIELD_LABEL].text);
  holder->ppi = fields[FIELD_PPI].number;
  holder->end_mm = fields[FIELD_END_MM].number;
  holder->width_mm = fields[FIELD_WIDTH_MM].number;
  return 0;
}

static size_t get_id_length(const char* name) {
  return strlen(name) - FILE_NAME_SUFFIX_LENGTH;
}

static void fill_entry(holder_entry* entry, const ft_holder_file* file) {
  char reason[FT_HOLDER_REASON_MAX];
  char id[FT_HOLDER_ID_MAX];
  memset(entry, 0, sizeof *entry);
  memset(id, 0, sizeof id);
  memcpy(id, file->name, get_id_length(file->name));
  entry->bytes = file->bytes;
  entry->length = file->length;
  entry->is_valid =
    ft_read_holder_definition(id, (const char*)file->bytes, file->length,
                              &entry->holder_with_only_its_id_when_invalid,
                              reason) == 0;
  memcpy(entry->holder_with_only_its_id_when_invalid.id, id, sizeof id);
}

static const char* get_entry_id(const holder_entry* entry) {
  return entry->holder_with_only_its_id_when_invalid.id;
}

static bool is_name_taken_before(const ft_holder_file* files, uint32_t index) {
  for(uint32_t before = 0; before < index; before++) {
    if(ft_is_holder_file_name(files[before].name) &&
       strcmp(files[before].name, files[index].name) == 0) {
      return true;
    }
  }
  return false;
}

static bool are_holder_files_loadable(const ft_holder_file* files,
                                      uint32_t count) {
  uint32_t holder_files = 0;
  for(uint32_t index = 0; index < count; index++) {
    if(!ft_is_holder_file_name(files[index].name)) continue;
    if(is_name_taken_before(files, index)) return false;
    holder_files++;
  }
  return holder_files <= FT_HOLDER_COUNT_MAX;
}

int32_t ft_load_holders(const ft_holder_file* files, uint32_t count) {
  if(!are_holder_files_loadable(files, count)) return -1;
  registry_count = 0;
  for(uint32_t index = 0; index < count; index++) {
    if(!ft_is_holder_file_name(files[index].name)) continue;
    holder_entry entry;
    fill_entry(&entry, &files[index]);
    uint32_t place = registry_count;
    while(place > 0 && strcmp(get_entry_id(&registry[place - 1]),
                              get_entry_id(&entry)) > 0) {
      registry[place] = registry[place - 1];
      place--;
    }
    registry[place] = entry;
    registry_count++;
  }
  return 0;
}

const char* ft_get_holder_id_at(uint32_t index) {
  if(index >= registry_count) return NULL;
  return get_entry_id(&registry[index]);
}

static const holder_entry* find_entry(const char* id) {
  if(id == NULL) return NULL;
  for(uint32_t index = 0; index < registry_count; index++) {
    if(strcmp(get_entry_id(&registry[index]), id) == 0) return &registry[index];
  }
  return NULL;
}

const ft_holder* ft_find_holder(const char* id) {
  const holder_entry* entry = find_entry(id);
  if(entry == NULL || !entry->is_valid) return NULL;
  return &entry->holder_with_only_its_id_when_invalid;
}

int32_t ft_check_holder(const char* id, char reason[FT_HOLDER_REASON_MAX]) {
  const holder_entry* entry = find_entry(id);
  if(entry == NULL) {
    refuse(reason, id != NULL ? id : "", "unknown");
    return -1;
  }
  if(!entry->is_valid) {
    ft_holder refused_again;
    return ft_read_holder_definition(id, (const char*)entry->bytes,
                                     entry->length, &refused_again, reason);
  }
  reason[0] = 0;
  return 0;
}

const uint8_t* ft_get_holder_text(const char* id, size_t* length) {
  const holder_entry* entry = find_entry(id);
  if(entry == NULL) return NULL;
  *length = entry->length;
  return entry->bytes;
}

double ft_get_holder_scale_ceiling_ppi(const ft_holder* holder) {
  return get_scale_ceiling_ppi(holder->width_mm);
}

double ft_get_holder_across_offset_mm(const ft_holder* holder) {
  return FT_HOLDER_CENTRE_LINE_ACROSS_MM - holder->width_mm / 2;
}

int32_t ft_get_holder_across_offset_um(const ft_holder* holder) {
  return (int32_t)lround(ft_get_holder_across_offset_mm(holder) * UM_PER_MM);
}

int32_t ft_get_holder_width_um(const ft_holder* holder) {
  return (int32_t)lround(holder->width_mm * UM_PER_MM);
}

int32_t ft_get_holder_end_um(const ft_holder* holder) {
  return (int32_t)lround(holder->end_mm * UM_PER_MM);
}

double ft_get_ccd_pixel_from_holder_mm(const ft_holder* holder,
                                       double across_mm, double scale_ppi,
                                       int32_t ccd_centre_pixel) {
  return ft_get_ccd_pixel_from_mm(
    across_mm + ft_get_holder_across_offset_mm(holder), scale_ppi,
    ccd_centre_pixel);
}

void ft_get_holder_ccd_reach_mm(const ft_holder* holder, double ppi,
                                int32_t bin, int32_t ccd_centre_pixel,
                                double* first_across_mm,
                                double* last_across_mm) {
  double offset_mm = ft_get_holder_across_offset_mm(holder);
  ft_get_ccd_reach_mm(ppi, bin, ccd_centre_pixel, first_across_mm,
                      last_across_mm);
  *first_across_mm -= offset_mm;
  *last_across_mm -= offset_mm;
}

bool ft_can_holder_scan_ppi(const ft_holder* holder, double ppi) {
  return ft_is_ppi_supported(ppi, ft_get_holder_scale_ceiling_ppi(holder));
}

const int32_t ft_listed_ppis[] = {1220, 1730, 2450, 3000,
                                  3460, 4000, 4800, 6300};
const uint32_t ft_listed_ppi_count =
  sizeof ft_listed_ppis / sizeof ft_listed_ppis[0];

int32_t ft_get_holder_highest_listed_ppi(const ft_holder* holder) {
  for(uint32_t index = ft_listed_ppi_count; index > 0; index--) {
    if(ft_can_holder_scan_ppi(holder, ft_listed_ppis[index - 1])) {
      return ft_listed_ppis[index - 1];
    }
  }
  return 0;
}
