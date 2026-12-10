/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_record.h"

#include <string.h>

#include "ft_endian.h"

#define HEAD_TYPE_OFFSET 0
#define HEAD_INDEX_OFFSET 1
#define HEAD_LENGTH_OFFSET 5
#define END_CROP_PREFIX "crop="
#define DECIMAL_DIGITS_A_NUMBER_MAY_HAVE 9

static bool is_space(char character) {
  return character == ' ' ||
         character == '\t' ||
         character == '\r' ||
         character == '\f' ||
         character == '\v';
}

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static bool is_word_character(char character) {
  return (character >= 'a' && character <= 'z') ||
         (character >= 'A' && character <= 'Z') ||
         is_digit(character) ||
         character == '_';
}

static bool read_whole_number(const char* text, size_t length,
                              uint32_t* number) {
  if(length == 0 || length > DECIMAL_DIGITS_A_NUMBER_MAY_HAVE) return false;
  uint32_t value = 0;
  for(size_t index = 0; index < length; index++) {
    if(is_digit(text[index]) == false) return false;
    value = value * 10 + (uint32_t)(text[index] - '0');
  }
  *number = value;
  return true;
}

void qx_cli_record_read_head(const uint8_t head[QX_CLI_RECORD_HEAD_BYTES],
                             qx_cli_record* record) {
  record->type = head[HEAD_TYPE_OFFSET];
  record->index = ft_read_little_endian32(head + HEAD_INDEX_OFFSET);
  record->length = ft_read_little_endian32(head + HEAD_LENGTH_OFFSET);
  record->body = NULL;
}

bool qx_cli_record_read_whole(const uint8_t* bytes, size_t length,
                              qx_cli_record* record) {
  if(length < QX_CLI_RECORD_HEAD_BYTES) return false;
  qx_cli_record_read_head(bytes, record);
  if(record->length != length - QX_CLI_RECORD_HEAD_BYTES) return false;
  record->body = bytes + QX_CLI_RECORD_HEAD_BYTES;
  return true;
}

bool qx_cli_record_ends_task_data(const qx_cli_record* record) {
  if(record->type == QX_CLI_RECORD_ERROR) return true;
  if(record->type != QX_CLI_RECORD_END) return false;
  const char* text = (const char*)record->body;
  size_t prefix = sizeof END_CROP_PREFIX - 1;
  if(record->length <= prefix || memcmp(text, END_CROP_PREFIX, prefix) != 0) {
    return true;
  }
  size_t digits = 0;
  while(prefix + digits < record->length && is_digit(text[prefix + digits])) {
    digits++;
  }
  for(size_t index = 0; index < digits; index++) {
    if(text[prefix + index] != '0') return false;
  }
  return true;
}

bool qx_cli_record_ends_crop(const qx_cli_record* record, uint32_t crop) {
  if(record->type != QX_CLI_RECORD_END) return false;
  const char* text = (const char*)record->body;
  size_t prefix = sizeof END_CROP_PREFIX - 1;
  if(record->length <= prefix || memcmp(text, END_CROP_PREFIX, prefix) != 0) {
    return false;
  }
  size_t digits = 0;
  while(prefix + digits < record->length && is_digit(text[prefix + digits])) {
    digits++;
  }
  uint32_t number = 0;
  return read_whole_number(text + prefix, digits, &number) && number == crop;
}

static bool read_line_value(const char* line, size_t length, const char* key,
                            const char** value, size_t* value_length) {
  size_t at = 0;
  while(at < length && is_space(line[at])) at++;
  size_t word_start = at;
  while(at < length && is_word_character(line[at])) at++;
  size_t word_length = at - word_start;
  if(word_length == 0 ||
     word_length != strlen(key) ||
     memcmp(line + word_start, key, word_length) != 0) {
    return false;
  }
  while(at < length && is_space(line[at])) at++;
  if(at == length || line[at] != '=') return false;
  at++;
  while(at < length && is_space(line[at])) at++;
  size_t end = length;
  while(end > at && is_space(line[end - 1])) end--;
  *value = line + at;
  *value_length = end - at;
  return true;
}

static bool find_last_value(const char* text, size_t length, const char* key,
                            const char** value, size_t* value_length) {
  bool is_found = false;
  size_t line_start = 0;
  for(;;) {
    const char* newline = memchr(text + line_start, '\n', length - line_start);
    size_t line_end = newline != NULL ? (size_t)(newline - text) : length;
    if(read_line_value(text + line_start, line_end - line_start, key, value,
                       value_length)) {
      is_found = true;
    }
    if(newline == NULL) return is_found;
    line_start = line_end + 1;
  }
}

bool qx_cli_record_header_word(const char* text, size_t length, const char* key,
                               char value[QX_CLI_RECORD_WORD_BYTES]) {
  const char* found = NULL;
  size_t found_length = 0;
  value[0] = '\0';
  if(find_last_value(text, length, key, &found, &found_length) == false ||
     found_length >= QX_CLI_RECORD_WORD_BYTES) {
    return false;
  }
  memcpy(value, found, found_length);
  value[found_length] = '\0';
  return true;
}

uint32_t qx_cli_record_header_number_or_0(const char* text, size_t length,
                                          const char* key) {
  const char* found = NULL;
  size_t found_length = 0;
  uint32_t number = 0;
  if(find_last_value(text, length, key, &found, &found_length) == false ||
     read_whole_number(found, found_length, &number) == false) {
    return 0;
  }
  return number;
}
