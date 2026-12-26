/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_log.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "qx_json.h"
#include "qx_log_index.h"
#include "qx_log_json.h"

#define LOG_HEADER_BYTES 8
#define LOG_FORMAT_NUMBER_OFFSET 6
#define LOG_NEWLINE_OFFSET 7
#define LOG_FORMAT_NUMBER 1
#define LOG_MAGIC_BYTES 6
#define LOG_OPCODE_WORD 1
#define LOG_OPCODE_BLOCK 2
#define LOG_OPCODE_KIND 3
#define LOG_OPCODE_FIRST_LINE 16
#define LOG_MAX_NESTING 8
#define LOG_FIRST_CAPACITY_ITEMS 16
#define LOG_WORD_BYTES_MAX 64
#define LOG_VARINT_BYTES_MAX 10
#define LOG_EXACT_INTEGER_LIMIT 9007199254740992
#define LOG_VARINT_PART_BITS 7
#define LOG_VARINT_LAST_SHIFT 63
#define LOG_FLOAT_BYTES 8
#define LOG_FIRST_WHOLE_NUMBER_TYPE 128

typedef enum log_status {
  LOG_OK = 0,
  LOG_MALFORMED = 1,
  LOG_FAILED = -1
} log_status;

typedef enum log_value_type {
  LOG_VALUE_NULL,
  LOG_VALUE_FALSE,
  LOG_VALUE_TRUE,
  LOG_VALUE_SIGNED,
  LOG_VALUE_FLOAT,
  LOG_VALUE_WORD,
  LOG_VALUE_TEXT,
  LOG_VALUE_LIST,
  LOG_VALUE_PAIRS
} log_value_type;

typedef enum log_shape {
  LOG_SHAPE_OTHER,
  LOG_SHAPE_NUMBER,
  LOG_SHAPE_TEXT
} log_shape;

typedef struct log_cursor {
  const uint8_t* at;
  const uint8_t* end;
} log_cursor;

typedef struct log_kind {
  size_t topic_word;
  size_t first_field_word;
  size_t field_count;
} log_kind;

typedef struct log_value {
  log_shape shape;
  double number;
  qx_log_text text;
} log_value;

typedef struct log_reader {
  const uint8_t* bytes;
  size_t length;
  ft_err* error;
  bool is_indexing;
  size_t output_bytes;
  qx_log_end end;
  qx_log_text* words;
  size_t word_count;
  size_t word_capacity;
  log_kind* kinds;
  size_t kind_count;
  size_t kind_capacity;
  size_t* field_words;
  size_t field_word_count;
  size_t field_word_capacity;
  qx_log_id* causes;
  size_t cause_count;
  size_t cause_capacity;
  uint64_t* line_frames;
  size_t line_frame_count;
  size_t line_frame_capacity;
  bool has_block;
  uint64_t block;
  int64_t previous_ms;
  uint64_t lines_in_block;
  uint64_t last_block;
  uint64_t total_lines;
  size_t whole_bytes;
  qx_log_map map;
} log_reader;

static size_t bytes_left(const log_cursor* cursor) {
  return (size_t)(cursor->end - cursor->at);
}

static bool read_varint(log_cursor* cursor, uint64_t* value) {
  uint64_t result = 0;
  for(unsigned shift = 0; shift <= LOG_VARINT_LAST_SHIFT;
      shift += LOG_VARINT_PART_BITS) {
    if(cursor->at == cursor->end) return false;
    uint8_t byte = *cursor->at++;
    uint64_t part = byte & 0x7f;
    if(shift == LOG_VARINT_LAST_SHIFT && part > 1) return false;
    result |= part << shift;
    if((byte & 0x80) == 0) {
      *value = result;
      return true;
    }
  }
  return false;
}

static bool read_signed_varint(log_cursor* cursor, int64_t* value) {
  uint64_t zigzag;
  if(read_varint(cursor, &zigzag) == false) return false;
  *value = (int64_t)(zigzag >> 1) ^ -(int64_t)(zigzag & 1);
  return true;
}

static bool is_exact_integer_range(int64_t value) {
  return value >= -LOG_EXACT_INTEGER_LIMIT && value <= LOG_EXACT_INTEGER_LIMIT;
}

static bool text_is(qx_log_text text, const char* word) {
  return text.length == strlen(word) &&
         memcmp(text.bytes, word, text.length) == 0;
}

static int32_t grow_array(void** array, size_t* capacity, size_t needed,
                          size_t item_bytes, ft_err* error) {
  size_t grown_capacity = *capacity ? *capacity : LOG_FIRST_CAPACITY_ITEMS;
  void* grown;
  if(needed <= *capacity) return 0;
  while(grown_capacity < needed) {
    if(grown_capacity > SIZE_MAX / 2) return ft_fail(error, "out of memory");
    grown_capacity *= 2;
  }
  if(grown_capacity > SIZE_MAX / item_bytes) {
    return ft_fail(error, "out of memory");
  }
  grown = realloc(*array, grown_capacity * item_bytes);
  if(grown == NULL) return ft_fail(error, "out of memory");
  *array = grown;
  *capacity = grown_capacity;
  return 0;
}

static log_status push_word(log_reader* reader, qx_log_text word) {
  if(grow_array((void**)&reader->words, &reader->word_capacity,
                reader->word_count + 1, sizeof *reader->words,
                reader->error) != 0)
    return LOG_FAILED;
  reader->words[reader->word_count++] = word;
  return LOG_OK;
}

static log_status push_field_word(log_reader* reader, size_t word) {
  if(grow_array((void**)&reader->field_words, &reader->field_word_capacity,
                reader->field_word_count + 1, sizeof *reader->field_words,
                reader->error) != 0)
    return LOG_FAILED;
  reader->field_words[reader->field_word_count++] = word;
  return LOG_OK;
}

static log_status push_kind(log_reader* reader, log_kind kind) {
  if(grow_array((void**)&reader->kinds, &reader->kind_capacity,
                reader->kind_count + 1, sizeof *reader->kinds,
                reader->error) != 0)
    return LOG_FAILED;
  reader->kinds[reader->kind_count++] = kind;
  return LOG_OK;
}

static log_status push_cause(log_reader* reader, qx_log_id cause) {
  if(grow_array((void**)&reader->causes, &reader->cause_capacity,
                reader->cause_count + 1, sizeof *reader->causes,
                reader->error) != 0)
    return LOG_FAILED;
  reader->causes[reader->cause_count++] = cause;
  return LOG_OK;
}

static log_status push_line_frame(log_reader* reader, double number) {
  if(reader->is_indexing == false) return LOG_OK;
  if(number >= 0 &&
     number <= LOG_EXACT_INTEGER_LIMIT &&
     number == floor(number)) {
    if(grow_array((void**)&reader->line_frames, &reader->line_frame_capacity,
                  reader->line_frame_count + 1, sizeof *reader->line_frames,
                  reader->error) != 0)
      return LOG_FAILED;
    reader->line_frames[reader->line_frame_count++] = (uint64_t)number;
  }
  return LOG_OK;
}

static bool is_name_the_line_already_has(qx_log_text name) {
  return text_is(name, "id") ||
         text_is(name, "t") ||
         text_is(name, "topic") ||
         text_is(name, "cause");
}

static log_status count_output(log_reader* reader, size_t bytes) {
  if(bytes > QX_LOG_OUTPUT_LIMIT_BYTES - reader->output_bytes) {
    ft_fail(reader->error, QX_LOG_TOO_MUCH_MESSAGE);
    return LOG_FAILED;
  }
  reader->output_bytes += bytes;
  return LOG_OK;
}

static log_status put_bytes(log_reader* reader, qx_out* out, const void* bytes,
                            size_t length) {
  if(reader->is_indexing) return LOG_OK;
  log_status status = count_output(reader, length);
  if(status != LOG_OK) return status;
  return qx_out_append_bytes(out, bytes, length, reader->error) == 0
           ? LOG_OK
           : LOG_FAILED;
}

static log_status put_word(log_reader* reader, qx_out* out, const char* text) {
  return put_bytes(reader, out, text, strlen(text));
}

static log_status put_id(log_reader* reader, qx_out* out, qx_log_id id) {
  if(reader->is_indexing) return LOG_OK;
  size_t before = out->length;
  if(qx_log_append_id(out, id, reader->error) != 0) return LOG_FAILED;
  return count_output(reader, out->length - before);
}

static log_status write_text(log_reader* reader, qx_out* out,
                             qx_log_text text) {
  if(reader->is_indexing) return LOG_OK;
  size_t before = out->length;
  if(qx_log_append_text(out, text, reader->error) != 0) return LOG_FAILED;
  return count_output(reader, out->length - before);
}

static log_status write_name(log_reader* reader, qx_out* out,
                             qx_log_text name) {
  if(reader->is_indexing) return LOG_OK;
  size_t before = out->length;
  if(is_name_the_line_already_has(name)) {
    if(qx_out_append_bytes(out, "\"_", 2, reader->error) != 0)
      return LOG_FAILED;
    if(qx_log_append_text_body(out, name, reader->error) != 0)
      return LOG_FAILED;
    if(qx_out_append_bytes(out, "\"", 1, reader->error) != 0) return LOG_FAILED;
    return count_output(reader, out->length - before);
  }
  return write_text(reader, out, name);
}

static log_status write_number(log_reader* reader, qx_out* out, double number) {
  char digits[QX_JSON_JS_NUMBER_TEXT_BYTES];
  ft_text_buffer buffer = {digits, sizeof digits, 0};
  if(reader->is_indexing) return LOG_OK;
  if(isfinite(number) == false) return put_word(reader, out, "null");
  qx_json_write_js_number(number, &buffer);
  return put_bytes(reader, out, digits, buffer.length);
}

static log_status read_text_of_length(log_cursor* cursor, uint64_t length,
                                      qx_log_text* text) {
  if(length > bytes_left(cursor)) return LOG_MALFORMED;
  text->bytes = cursor->at;
  text->length = (size_t)length;
  cursor->at += length;
  return LOG_OK;
}

static log_status read_word_index(const log_reader* reader, log_cursor* cursor,
                                  size_t* index) {
  uint64_t number;
  if(read_varint(cursor, &number) == false) return LOG_MALFORMED;
  if(number >= reader->word_count) return LOG_MALFORMED;
  *index = (size_t)number;
  return LOG_OK;
}

static log_status read_word_number(const log_reader* reader, log_cursor* cursor,
                                   qx_log_text* word) {
  size_t index;
  log_status status = read_word_index(reader, cursor, &index);
  if(status == LOG_OK) *word = reader->words[index];
  return status;
}

static log_status read_float(log_cursor* cursor, double* number) {
  uint64_t bits = 0;
  if(bytes_left(cursor) < LOG_FLOAT_BYTES) return LOG_MALFORMED;
  for(size_t i = 0; i < LOG_FLOAT_BYTES; i++)
    bits |= (uint64_t)cursor->at[i] << (8 * i);
  cursor->at += LOG_FLOAT_BYTES;
  memcpy(number, &bits, sizeof *number);
  return LOG_OK;
}

static log_status write_value(log_reader* reader, qx_out* out,
                              log_cursor* cursor, size_t depth,
                              bool collects_frames, log_value* value);

static log_status write_list(log_reader* reader, qx_out* out,
                             log_cursor* cursor, size_t depth,
                             bool collects_frames) {
  uint64_t count;
  log_status status = put_word(reader, out, "[");
  if(read_varint(cursor, &count) == false || count > bytes_left(cursor))
    return LOG_MALFORMED;
  for(uint64_t i = 0; i < count && status == LOG_OK; i++) {
    log_value element = {LOG_SHAPE_OTHER, 0, {NULL, 0}};
    if(i > 0) status = put_word(reader, out, ",");
    if(status == LOG_OK)
      status = write_value(reader, out, cursor, depth + 1, false, &element);
    if(status == LOG_OK && collects_frames && element.shape == LOG_SHAPE_NUMBER)
      status = push_line_frame(reader, element.number);
  }
  return status == LOG_OK ? put_word(reader, out, "]") : status;
}

static log_status write_pairs(log_reader* reader, qx_out* out,
                              log_cursor* cursor, size_t depth) {
  uint64_t count;
  log_status status = put_word(reader, out, "{");
  if(read_varint(cursor, &count) == false || count > bytes_left(cursor) / 2)
    return LOG_MALFORMED;
  for(uint64_t i = 0; i < count && status == LOG_OK; i++) {
    qx_log_text key;
    log_value member = {LOG_SHAPE_OTHER, 0, {NULL, 0}};
    if(i > 0) status = put_word(reader, out, ",");
    if(status == LOG_OK) status = read_word_number(reader, cursor, &key);
    if(status == LOG_OK) status = write_text(reader, out, key);
    if(status == LOG_OK) status = put_word(reader, out, ":");
    if(status == LOG_OK)
      status = write_value(reader, out, cursor, depth + 1, false, &member);
  }
  return status == LOG_OK ? put_word(reader, out, "}") : status;
}

static log_status write_number_value(log_reader* reader, qx_out* out,
                                     double number, log_value* value) {
  value->shape = LOG_SHAPE_NUMBER;
  value->number = number;
  return write_number(reader, out, number);
}

static log_status write_text_value(log_reader* reader, qx_out* out,
                                   qx_log_text text, log_value* value) {
  value->shape = LOG_SHAPE_TEXT;
  value->text = text;
  return write_text(reader, out, text);
}

static log_status write_value(log_reader* reader, qx_out* out,
                              log_cursor* cursor, size_t depth,
                              bool collects_frames, log_value* value) {
  uint8_t type;
  uint64_t length;
  int64_t whole;
  double number;
  qx_log_text text;
  log_status status;
  if(cursor->at == cursor->end) return LOG_MALFORMED;
  type = *cursor->at++;
  if(type >= LOG_FIRST_WHOLE_NUMBER_TYPE) {
    return write_number_value(
      reader, out, (double)(type - LOG_FIRST_WHOLE_NUMBER_TYPE), value);
  }
  switch((log_value_type)type) {
    case LOG_VALUE_NULL:
      return put_word(reader, out, "null");
    case LOG_VALUE_FALSE:
      return put_word(reader, out, "false");
    case LOG_VALUE_TRUE:
      return put_word(reader, out, "true");
    case LOG_VALUE_SIGNED:
      if(read_signed_varint(cursor, &whole) == false) return LOG_MALFORMED;
      return write_number_value(reader, out, (double)whole, value);
    case LOG_VALUE_FLOAT:
      status = read_float(cursor, &number);
      if(status != LOG_OK) return status;
      return write_number_value(reader, out, number, value);
    case LOG_VALUE_WORD:
      status = read_word_number(reader, cursor, &text);
      if(status != LOG_OK) return status;
      return write_text_value(reader, out, text, value);
    case LOG_VALUE_TEXT:
      if(read_varint(cursor, &length) == false) return LOG_MALFORMED;
      status = read_text_of_length(cursor, length, &text);
      if(status != LOG_OK) return status;
      if(qx_log_is_utf8(text) == false) return LOG_MALFORMED;
      return write_text_value(reader, out, text, value);
    case LOG_VALUE_LIST:
      if(depth >= LOG_MAX_NESTING) return LOG_MALFORMED;
      return write_list(reader, out, cursor, depth, collects_frames);
    case LOG_VALUE_PAIRS:
      if(depth >= LOG_MAX_NESTING) return LOG_MALFORMED;
      return write_pairs(reader, out, cursor, depth);
  }
  return LOG_MALFORMED;
}

static log_status remember_line(log_reader* reader, qx_log_text topic,
                                qx_log_id id) {
  int32_t status =
    qx_log_map_remember_topic(&reader->map, topic, id, reader->error);
  for(size_t i = 0; i < reader->line_frame_count && status == 0; i++)
    status = qx_log_map_remember_frame(&reader->map, reader->line_frames[i],
                                       topic, id, reader->error);
  return status == 0 ? LOG_OK : LOG_FAILED;
}

static log_status read_causes(log_reader* reader, log_cursor* payload,
                              uint64_t line_number) {
  uint64_t count;
  if(read_varint(payload, &count) == false || count > bytes_left(payload))
    return LOG_MALFORMED;
  reader->cause_count = 0;
  for(uint64_t i = 0; i < count; i++) {
    uint64_t code;
    qx_log_id cause;
    if(read_varint(payload, &code) == false) return LOG_MALFORMED;
    if((code & 1) == 0) {
      uint64_t distance = code >> 1;
      if(distance < 1 || distance >= line_number) return LOG_MALFORMED;
      cause = (qx_log_id){reader->block, line_number - distance};
    } else {
      cause.block = code >> 1;
      if(read_varint(payload, &cause.line) == false || cause.line < 1)
        return LOG_MALFORMED;
    }
    if(push_cause(reader, cause) != LOG_OK) return LOG_FAILED;
  }
  return LOG_OK;
}

static log_status read_time(const log_reader* reader, log_cursor* payload,
                            int64_t* time_ms) {
  int64_t delta_ms;
  if(read_signed_varint(payload, &delta_ms) == false) return LOG_MALFORMED;
  if(is_exact_integer_range(delta_ms) == false) return LOG_MALFORMED;
  *time_ms = reader->previous_ms + delta_ms;
  return is_exact_integer_range(*time_ms) ? LOG_OK : LOG_MALFORMED;
}

static log_status write_fields(log_reader* reader, qx_out* out,
                               log_cursor* payload, const log_kind* kind) {
  log_status status = LOG_OK;
  reader->line_frame_count = 0;
  for(size_t i = 0; i < kind->field_count && status == LOG_OK; i++) {
    size_t name_word = reader->field_words[kind->first_field_word + i];
    qx_log_text name = reader->words[name_word];
    bool is_frames = text_is(name, "frames");
    log_value value = {LOG_SHAPE_OTHER, 0, {NULL, 0}};
    status = put_word(reader, out, ",");
    if(status == LOG_OK) status = write_name(reader, out, name);
    if(status == LOG_OK) status = put_word(reader, out, ":");
    if(status == LOG_OK)
      status = write_value(reader, out, payload, 0, is_frames, &value);
    if(status == LOG_OK &&
       text_is(name, "frame") &&
       value.shape == LOG_SHAPE_NUMBER)
      status = push_line_frame(reader, value.number);
  }
  return status;
}

static log_status write_line_json(log_reader* reader, qx_out* out,
                                  log_cursor* payload, const log_kind* kind,
                                  qx_log_id id, int64_t time_ms) {
  log_status status = LOG_OK;
  status = put_word(reader, out, "{\"id\":");
  if(status == LOG_OK) status = put_id(reader, out, id);
  if(status == LOG_OK) status = put_word(reader, out, ",\"t\":");
  if(status == LOG_OK) status = write_number(reader, out, (double)time_ms);
  if(status == LOG_OK) status = put_word(reader, out, ",\"topic\":");
  if(status == LOG_OK)
    status = write_text(reader, out, reader->words[kind->topic_word]);
  if(status == LOG_OK) status = write_fields(reader, out, payload, kind);
  if(status == LOG_OK && reader->cause_count > 0)
    status = put_word(reader, out, ",\"cause\":[");
  for(size_t i = 0; i < reader->cause_count && status == LOG_OK; i++) {
    if(i > 0) status = put_word(reader, out, ",");
    if(status == LOG_OK) status = put_id(reader, out, reader->causes[i]);
  }
  if(status == LOG_OK && reader->cause_count > 0)
    status = put_word(reader, out, "]");
  return status == LOG_OK ? put_word(reader, out, "}\n") : status;
}

static log_status read_line(log_reader* reader, qx_out* out,
                            uint64_t kind_number, log_cursor* payload) {
  const log_kind* kind;
  qx_log_id id;
  int64_t time_ms;
  size_t length_before = reader->is_indexing ? 0 : out->length;
  size_t output_bytes_before = reader->output_bytes;
  log_status status;
  if(reader->has_block == false || kind_number >= reader->kind_count)
    return LOG_MALFORMED;
  kind = &reader->kinds[kind_number];
  id = (qx_log_id){reader->block, reader->lines_in_block + 1};
  status = read_time(reader, payload, &time_ms);
  if(status == LOG_OK) status = read_causes(reader, payload, id.line);
  if(status == LOG_OK)
    status = write_line_json(reader, out, payload, kind, id, time_ms);
  if(status == LOG_OK && payload->at != payload->end) status = LOG_MALFORMED;
  if(status == LOG_OK && reader->is_indexing)
    status = remember_line(reader, reader->words[kind->topic_word], id);
  if(status != LOG_OK) {
    if(reader->is_indexing == false) qx_out_set_length(out, length_before);
    reader->output_bytes = output_bytes_before;
    return status;
  }
  reader->lines_in_block++;
  reader->total_lines++;
  reader->previous_ms = time_ms;
  return LOG_OK;
}

static log_status read_block(log_reader* reader, log_cursor* payload) {
  uint64_t block;
  uint64_t start_ms;
  if(read_varint(payload, &block) == false) return LOG_MALFORMED;
  if(read_varint(payload, &start_ms) == false) return LOG_MALFORMED;
  if(start_ms > LOG_EXACT_INTEGER_LIMIT || payload->at != payload->end)
    return LOG_MALFORMED;
  reader->word_count = 0;
  reader->kind_count = 0;
  reader->field_word_count = 0;
  reader->has_block = true;
  reader->block = block;
  reader->last_block = block;
  reader->previous_ms = (int64_t)start_ms;
  reader->lines_in_block = 0;
  return LOG_OK;
}

static log_status read_kind(log_reader* reader, log_cursor* payload) {
  log_kind kind = {0, reader->field_word_count, 0};
  uint64_t field_count;
  log_status status = read_word_index(reader, payload, &kind.topic_word);
  if(status != LOG_OK) return status;
  if(read_varint(payload, &field_count) == false) return LOG_MALFORMED;
  if(field_count > bytes_left(payload)) return LOG_MALFORMED;
  for(uint64_t i = 0; i < field_count; i++) {
    size_t field_word;
    status = read_word_index(reader, payload, &field_word);
    if(status != LOG_OK) return status;
    status = push_field_word(reader, field_word);
    if(status != LOG_OK) return status;
  }
  if(payload->at != payload->end) return LOG_MALFORMED;
  kind.field_count = (size_t)field_count;
  return push_kind(reader, kind);
}

static log_status read_word(log_reader* reader, log_cursor* payload) {
  qx_log_text word = {payload->at, bytes_left(payload)};
  payload->at = payload->end;
  if(word.length > LOG_WORD_BYTES_MAX) return LOG_MALFORMED;
  if(qx_log_is_utf8(word) == false) return LOG_MALFORMED;
  return push_word(reader, word);
}

static log_status read_record(log_reader* reader, qx_out* out, uint64_t opcode,
                              log_cursor* payload) {
  switch(opcode) {
    case LOG_OPCODE_WORD:
      return read_word(reader, payload);
    case LOG_OPCODE_BLOCK:
      return read_block(reader, payload);
    case LOG_OPCODE_KIND:
      return read_kind(reader, payload);
    default:
      break;
  }
  if(opcode >= LOG_OPCODE_FIRST_LINE)
    return read_line(reader, out, opcode - LOG_OPCODE_FIRST_LINE, payload);
  return LOG_OK;
}

static bool is_varint_cut_by_the_end(log_cursor cursor) {
  size_t count = bytes_left(&cursor);
  for(const uint8_t* at = cursor.at; at < cursor.end; at++)
    if((*at & 0x80) == 0) return false;
  return count < LOG_VARINT_BYTES_MAX;
}

static log_status read_records(log_reader* reader, qx_out* out) {
  size_t at = LOG_HEADER_BYTES;
  reader->whole_bytes = at;
  reader->end = QX_LOG_END_WHOLE;
  while(at < reader->length) {
    log_cursor cursor = {reader->bytes + at, reader->bytes + reader->length};
    log_cursor before = cursor;
    uint64_t opcode;
    uint64_t size;
    log_cursor payload;
    log_status status;
    if(read_varint(&cursor, &opcode) == false) {
      reader->end = is_varint_cut_by_the_end(before) ? QX_LOG_END_CUT_OFF
                                                     : QX_LOG_END_MALFORMED;
      break;
    }
    before = cursor;
    if(read_varint(&cursor, &size) == false) {
      reader->end = is_varint_cut_by_the_end(before) ? QX_LOG_END_CUT_OFF
                                                     : QX_LOG_END_MALFORMED;
      break;
    }
    if(size > bytes_left(&cursor)) {
      reader->end = QX_LOG_END_CUT_OFF;
      break;
    }
    payload = (log_cursor){cursor.at, cursor.at + size};
    status = read_record(reader, out, opcode, &payload);
    if(status == LOG_FAILED) return status;
    if(status == LOG_MALFORMED) {
      reader->end = QX_LOG_END_MALFORMED;
      break;
    }
    at = (size_t)(payload.end - reader->bytes);
    reader->whole_bytes = at;
  }
  return LOG_OK;
}

static int32_t refuse_what_is_not_a_scan_log(const uint8_t* bytes,
                                             size_t length, ft_err* error) {
  static const uint8_t magic[LOG_MAGIC_BYTES] = {'v', 'd', 'l', 'o', 'g', 0};
  if(length < LOG_HEADER_BYTES || memcmp(bytes, magic, sizeof magic) != 0)
    return ft_fail(error, "not a scan log");
  if(bytes[LOG_FORMAT_NUMBER_OFFSET] > LOG_FORMAT_NUMBER)
    return ft_fail(error, "this log was made by a newer version");
  if(bytes[LOG_FORMAT_NUMBER_OFFSET] != LOG_FORMAT_NUMBER ||
     bytes[LOG_NEWLINE_OFFSET] != '\n')
    return ft_fail(error, "not a scan log");
  return 0;
}

static void free_reader(log_reader* reader) {
  free(reader->words);
  free(reader->kinds);
  free(reader->field_words);
  free(reader->causes);
  free(reader->line_frames);
  qx_log_map_free(&reader->map);
}

static void end_with_nul(qx_out* out) {
  if(qx_out_reserve_more(out, 0, NULL) == 0) out->bytes[out->length] = 0;
}

static log_status write_index(log_reader* reader, qx_out* json) {
  qx_log_summary summary = {reader->whole_bytes, reader->last_block,
                            reader->total_lines, reader->end};
  return qx_log_map_write_index(&reader->map, &summary,
                                QX_LOG_OUTPUT_LIMIT_BYTES, json,
                                reader->error) == 0
           ? LOG_OK
           : LOG_FAILED;
}

static log_status say_how_the_log_ends(const log_reader* reader, qx_out* out) {
  if(reader->end == QX_LOG_END_WHOLE) return LOG_OK;
  return qx_out_append_format(out, reader->error, "{\"end\":\"%s\"}\n",
                              qx_log_end_name(reader->end)) == 0
           ? LOG_OK
           : LOG_FAILED;
}

static int32_t decode(const uint8_t* bytes, size_t length, qx_out* lines,
                      qx_out* index, ft_err* error) {
  log_reader reader;
  log_status status;
  size_t lines_length_before = lines != NULL ? lines->length : 0;
  size_t index_length_before = index != NULL ? index->length : 0;
  if(refuse_what_is_not_a_scan_log(bytes, length, error) != 0) return -1;
  memset(&reader, 0, sizeof reader);
  reader.bytes = bytes;
  reader.length = length;
  reader.error = error;
  reader.is_indexing = index != NULL;
  status = read_records(&reader, lines);
  if(status == LOG_OK && lines != NULL)
    status = say_how_the_log_ends(&reader, lines);
  if(status == LOG_OK && index != NULL) status = write_index(&reader, index);
  free_reader(&reader);
  if(status != LOG_OK) {
    if(lines != NULL) qx_out_set_length(lines, lines_length_before);
    if(index != NULL) qx_out_set_length(index, index_length_before);
    return -1;
  }
  if(lines != NULL) end_with_nul(lines);
  if(index != NULL) end_with_nul(index);
  return 0;
}

int32_t qx_log_read(const uint8_t* bytes, size_t length, qx_out* json_lines,
                    ft_err* error) {
  return decode(bytes, length, json_lines, NULL, error);
}

int32_t qx_log_index(const uint8_t* bytes, size_t length, qx_out* json,
                     ft_err* error) {
  return decode(bytes, length, NULL, json, error);
}
