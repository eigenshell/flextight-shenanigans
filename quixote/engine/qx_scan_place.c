/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_scan_place.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FOR_EACH_MEMBER(m, list)                                           \
  for(const qx_json* m = (list) != NULL ? (list)->first : NULL; m != NULL; \
      m = m->next)

#define OLD_RECORD_FILE "scan.json"
#define OLD_PREVIEW_FILE "preview.dng"
#define OLD_STRIP_FILE "strip.dng"
#define PREVIEW_WORD "preview"

typedef struct place_of_preview {
  const char* folder;
  size_t folder_length;
  int32_t preview;
  bool is_old_record;
} place_of_preview;

typedef struct digit_run {
  size_t digits;
  int32_t value;
  bool is_too_big;
  bool has_leading_zero;
} digit_run;

typedef struct file_reading {
  bool is_readable;
  int32_t preview;
  int32_t frame;
} file_reading;

typedef enum name_kind {
  NAME_IGNORED,
  NAME_OLD_RECORD,
  NAME_PREVIEW_RECORD,
  NAME_PREVIEW_FILE,
  NAME_FRAME_FILE
} name_kind;

typedef struct read_name {
  name_kind kind;
  file_reading file;
  int32_t preview;
} read_name;

static bool is_string(const qx_json* value) {
  return value != NULL && value->type == QX_JSON_STRING;
}

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static digit_run read_digits(const char* text, size_t length, size_t start) {
  digit_run run = {0, 0, false, false};
  size_t position = start;
  while(position < length && is_digit(text[position])) {
    int32_t digit = text[position] - '0';
    if(run.value > (QX_SCAN_PLACE_NUMBER_LIMIT - digit) / 10) {
      run.is_too_big = true;
    } else {
      run.value = run.value * 10 + digit;
    }
    position++;
  }
  run.digits = position - start;
  run.has_leading_zero = run.digits > 0 && text[start] == '0';
  return run;
}

static bool is_number_from_one(const digit_run* run) {
  return run->digits > 0 &&
         run->is_too_big == false &&
         run->has_leading_zero == false &&
         run->value >= 1;
}

static bool has_text(const char* text, size_t length, size_t start,
                     const char* wanted) {
  size_t wanted_length = strlen(wanted);
  return length - start == wanted_length &&
         memcmp(text + start, wanted, wanted_length) == 0;
}

static int32_t read_numbered_preview(const char* name, size_t length,
                                     const char* ending) {
  size_t word_length = strlen(PREVIEW_WORD);
  if(length <= word_length || memcmp(name, PREVIEW_WORD, word_length) != 0)
    return 0;
  digit_run run = read_digits(name, length, word_length);
  if(is_number_from_one(&run) == false ||
     has_text(name, length, word_length + run.digits, ending) == false)
    return 0;
  return run.value;
}

static size_t length_before_dash_or_dot(const char* base, size_t length) {
  size_t cut = 0;
  while(cut < length && base[cut] != '-' && base[cut] != '.') cut++;
  return cut;
}

static file_reading read_file_base(const char* base, size_t base_length) {
  file_reading unreadable = {false, 0, 0};
  size_t length = length_before_dash_or_dot(base, base_length);
  digit_run first = read_digits(base, length, 0);
  if(first.digits == 0 || first.is_too_big) return unreadable;
  bool has_second_part = first.digits < length;
  if(has_second_part && base[first.digits] != '_') return unreadable;
  size_t second_start = first.digits + 1;
  bool second_is_one_digit = has_second_part &&
                             length - second_start == 1 &&
                             is_digit(base[second_start]);
  bool is_old_name =
    first.digits >= 2 &&
    (first.has_leading_zero || has_second_part == false || second_is_one_digit);
  if(is_old_name) {
    file_reading old_name = {first.value >= 1, 1, first.value};
    return old_name;
  }
  if(has_second_part == false || is_number_from_one(&first) == false)
    return unreadable;
  digit_run second = read_digits(base, length, second_start);
  if(second.digits < 2 || second.is_too_big || second.value < 1)
    return unreadable;
  file_reading new_name = {true, first.value, second.value};
  return new_name;
}

static bool drop_directory(const char** name, size_t* length) {
  static const char* const DIRECTORIES[] = {"out/thumbs/", "raw/", "out/"};
  for(size_t index = 0; index < sizeof DIRECTORIES / sizeof *DIRECTORIES;
      index++) {
    size_t directory_length = strlen(DIRECTORIES[index]);
    if(*length > directory_length &&
       memcmp(*name, DIRECTORIES[index], directory_length) == 0) {
      *name += directory_length;
      *length -= directory_length;
      return true;
    }
  }
  return false;
}

static bool is_old_lost_record_file(const char* name, size_t length) {
  return has_text(name, length, 0, OLD_PREVIEW_FILE) ||
         has_text(name, length, 0, OLD_STRIP_FILE);
}

static read_name read_path(const char* name, size_t length) {
  read_name ignored = {NAME_IGNORED, {false, 0, 0}, 0};
  if(drop_directory(&name, &length)) {
    if(memchr(name, '/', length) != NULL) return ignored;
    if(is_old_lost_record_file(name, length)) {
      read_name old_file = {NAME_PREVIEW_FILE, {false, 0, 0}, 1};
      return old_file;
    }
    int32_t preview = read_numbered_preview(name, length, ".dng");
    if(preview > 0) {
      read_name preview_file = {NAME_PREVIEW_FILE, {false, 0, 0}, preview};
      return preview_file;
    }
    file_reading file = read_file_base(name, length);
    if(file.is_readable == false) return ignored;
    read_name frame_file = {NAME_FRAME_FILE, file, file.preview};
    return frame_file;
  }
  if(memchr(name, '/', length) != NULL) return ignored;
  if(has_text(name, length, 0, OLD_RECORD_FILE)) {
    read_name old_record = {NAME_OLD_RECORD, {false, 0, 0}, 1};
    return old_record;
  }
  if(is_old_lost_record_file(name, length)) {
    read_name old_file = {NAME_PREVIEW_FILE, {false, 0, 0}, 1};
    return old_file;
  }
  int32_t record_preview = read_numbered_preview(name, length, ".json");
  if(record_preview > 0) {
    read_name record = {NAME_PREVIEW_RECORD, {false, 0, 0}, record_preview};
    return record;
  }
  int32_t file_preview = read_numbered_preview(name, length, ".dng");
  if(file_preview > 0) {
    read_name preview_file = {NAME_PREVIEW_FILE, {false, 0, 0}, file_preview};
    return preview_file;
  }
  return ignored;
}

static int32_t write_place(const place_of_preview* place, ft_text_buffer* out,
                           ft_err* error) {
  ft_append_text(out, "{\"id\":");
  if(place->is_old_record) {
    qx_json_write_string_bytes(place->folder, place->folder_length, out);
  } else {
    char suffix[32];
    int suffix_length =
      snprintf(suffix, sizeof suffix, ".preview%d", (int)place->preview);
    char* id = malloc(place->folder_length + (size_t)suffix_length + 1);
    if(id == NULL) return ft_fail(error, "out of memory");
    memcpy(id, place->folder, place->folder_length);
    memcpy(id + place->folder_length, suffix, (size_t)suffix_length);
    qx_json_write_string_bytes(id, place->folder_length + (size_t)suffix_length,
                               out);
    free(id);
  }
  ft_append_text(out, ",\"folder\":");
  qx_json_write_string_bytes(place->folder, place->folder_length, out);
  if(place->is_old_record) {
    ft_append_text(out, ",\"record\":\"" OLD_RECORD_FILE
                        "\",\"preview\":1,\"prefix\":\"\","
                        "\"preview_file\":\"" OLD_PREVIEW_FILE "\"}");
  } else {
    ft_append_format(out,
                     ",\"record\":\"preview%d.json\",\"preview\":%d,"
                     "\"prefix\":\"%d_\",\"preview_file\":\"preview%d.dng\"}",
                     (int)place->preview, (int)place->preview,
                     (int)place->preview, (int)place->preview);
  }
  return 0;
}

static bool is_text_property(const qx_json* in, const char* key,
                             const qx_json** value) {
  *value = qx_json_get(in, key);
  return is_string(*value);
}

int32_t qx_scan_place_write_place(const qx_json* in, ft_text_buffer* out,
                                  ft_err* error) {
  const qx_json* id;
  if(is_text_property(in, "id", &id) == false)
    return ft_fail(error, "place: id is not text");
  const qx_json* is_folder = qx_json_get(in, "is_folder");
  place_of_preview place = {id->string, id->string_length, 1, true};
  bool names_a_folder =
    is_folder != NULL && is_folder->type == QX_JSON_BOOL && is_folder->is_true;
  size_t dot = id->string_length;
  while(dot > 0 && id->string[dot - 1] != '.') dot--;
  if(names_a_folder == false && dot > 1) {
    int32_t preview =
      read_numbered_preview(id->string + dot, id->string_length - dot, "");
    if(preview > 0) {
      place.folder_length = dot - 1;
      place.preview = preview;
      place.is_old_record = false;
    }
  }
  return write_place(&place, out, error);
}

static int compare_keys(const void* a, const void* b) {
  int64_t left = *(const int64_t*)a;
  int64_t right = *(const int64_t*)b;
  return (left > right) - (left < right);
}

static int64_t key_of_record(const read_name* name) {
  return name->kind == NAME_OLD_RECORD ? 2 : (int64_t)name->preview * 2 + 1;
}

static bool is_record(const read_name* name) {
  return name->kind == NAME_OLD_RECORD || name->kind == NAME_PREVIEW_RECORD;
}

int32_t qx_scan_place_write_previews(const qx_json* in, ft_text_buffer* out,
                                     ft_err* error) {
  const qx_json* folder;
  if(is_text_property(in, "folder", &folder) == false)
    return ft_fail(error, "previews: folder is not text");
  const qx_json* names = qx_json_get(in, "names");
  size_t capacity = names != NULL ? names->count : 0;
  int64_t* keys = malloc((capacity + 1) * sizeof *keys);
  if(keys == NULL) return ft_fail(error, "out of memory");
  size_t key_count = 0;
  FOR_EACH_MEMBER(name, names) {
    if(is_string(name) == false || key_count >= capacity) continue;
    read_name read = read_path(name->string, name->string_length);
    if(is_record(&read)) keys[key_count++] = key_of_record(&read);
  }
  qsort(keys, key_count, sizeof *keys, compare_keys);
  ft_append_text(out, "{\"previews\":[");
  bool is_first = true;
  for(size_t index = 0; index < key_count; index++) {
    if(index > 0 && keys[index] == keys[index - 1]) continue;
    if(is_first == false) ft_append_text(out, ",");
    is_first = false;
    place_of_preview place = {folder->string, folder->string_length,
                              (int32_t)(keys[index] / 2), keys[index] % 2 == 0};
    if(write_place(&place, out, error) != 0) {
      free(keys);
      return -1;
    }
  }
  ft_append_text(out, "]}");
  free(keys);
  return 0;
}

int32_t qx_scan_place_write_next(const qx_json* in, ft_text_buffer* out,
                                 ft_err* error) {
  const qx_json* folder;
  if(is_text_property(in, "folder", &folder) == false)
    return ft_fail(error, "next: folder is not text");
  int32_t highest_preview = 0;
  FOR_EACH_MEMBER(name, qx_json_get(in, "names")) {
    if(is_string(name) == false) continue;
    read_name read = read_path(name->string, name->string_length);
    if(read.kind != NAME_IGNORED && read.preview > highest_preview)
      highest_preview = read.preview;
  }
  place_of_preview place = {folder->string, folder->string_length,
                            highest_preview + 1, false};
  return write_place(&place, out, error);
}

static int32_t whole_number_or_zero(const qx_json* value, int32_t limit) {
  if(value == NULL || value->type != QX_JSON_NUMBER) return 0;
  double number = value->number;
  if(number < 1 || number > limit || number != (double)(int32_t)number)
    return 0;
  return (int32_t)number;
}

int32_t qx_scan_place_write_first_frame(const qx_json* in, ft_text_buffer* out,
                                        ft_err* error) {
  int32_t preview = whole_number_or_zero(qx_json_get(in, "preview"),
                                         QX_SCAN_PLACE_NUMBER_LIMIT + 1);
  if(preview == 0)
    return ft_fail(error, "first_frame: preview is not a number from 1");
  int32_t highest_frame = 0;
  FOR_EACH_MEMBER(frame, qx_json_get(in, "frames")) {
    int32_t number = whole_number_or_zero(frame, QX_SCAN_PLACE_NUMBER_LIMIT);
    if(number > highest_frame) highest_frame = number;
  }
  FOR_EACH_MEMBER(name, qx_json_get(in, "names")) {
    if(is_string(name) == false) continue;
    read_name read = read_path(name->string, name->string_length);
    if(read.kind == NAME_FRAME_FILE &&
       read.file.preview < preview &&
       read.file.frame > highest_frame)
      highest_frame = read.file.frame;
  }
  ft_append_format(out, "{\"first_frame\":%d}", (int)highest_frame + 1);
  return 0;
}
