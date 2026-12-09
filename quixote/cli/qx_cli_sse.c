/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_sse.h"

#include <stdlib.h>
#include <string.h>

#define FIRST_TEXT_CAPACITY 256
#define DEFAULT_EVENT_NAME "message"

static int32_t append_bytes(qx_cli_sse_text* text, const char* bytes,
                            size_t length, ft_err* error) {
  if(length > QX_CLI_SSE_LINE_BYTES_MAX - text->length) {
    return ft_fail(error, "an event over %d bytes", QX_CLI_SSE_LINE_BYTES_MAX);
  }
  size_t needed = text->length + length + 1;
  if(needed > text->capacity) {
    size_t capacity =
      text->capacity == 0 ? FIRST_TEXT_CAPACITY : text->capacity;
    while(capacity < needed) capacity *= 2;
    char* grown = realloc(text->bytes, capacity);
    if(grown == NULL) return ft_fail(error, "out of memory for an event");
    text->bytes = grown;
    text->capacity = capacity;
  }
  memcpy(text->bytes + text->length, bytes, length);
  text->length += length;
  text->bytes[text->length] = '\0';
  return 0;
}

static void empty_text(qx_cli_sse_text* text) {
  text->length = 0;
  if(text->bytes != NULL) text->bytes[0] = '\0';
}

static void free_text(qx_cli_sse_text* text) {
  free(text->bytes);
  memset(text, 0, sizeof *text);
}

static int32_t copy_field(char* out, size_t capacity, const char* value,
                          const char* field_name, ft_err* error) {
  size_t length = strlen(value);
  if(length >= capacity) {
    return ft_fail(error, "an event %s over %zu bytes", field_name,
                   capacity - 1);
  }
  memcpy(out, value, length + 1);
  return 0;
}

static int32_t dispatch_event(qx_cli_sse_reader* reader, ft_err* error) {
  if(reader->has_data == false) {
    reader->name[0] = '\0';
    return 0;
  }
  qx_cli_sse_text* data = &reader->data;
  if(data->length > 0 && data->bytes[data->length - 1] == '\n') {
    data->bytes[--data->length] = '\0';
  }
  qx_cli_sse_event event = {
    reader->last_id,
    reader->name[0] != '\0' ? reader->name : DEFAULT_EVENT_NAME,
    data->bytes != NULL ? data->bytes : "", data->length};
  int32_t result = reader->on_event(reader->event_context, &event, error);
  empty_text(data);
  reader->has_data = false;
  reader->name[0] = '\0';
  return result;
}

static int32_t read_field(qx_cli_sse_reader* reader, char* line,
                          ft_err* error) {
  char* value = strchr(line, ':');
  if(value == NULL) {
    value = line + strlen(line);
  } else {
    *value++ = '\0';
    if(*value == ' ') value++;
  }
  if(strcmp(line, "event") == 0) {
    return copy_field(reader->name, sizeof reader->name, value, "name", error);
  }
  if(strcmp(line, "id") == 0) {
    return copy_field(reader->last_id, sizeof reader->last_id, value, "id",
                      error);
  }
  if(strcmp(line, "data") == 0) {
    reader->has_data = true;
    if(append_bytes(&reader->data, value, strlen(value), error) != 0) {
      return -1;
    }
    return append_bytes(&reader->data, "\n", 1, error);
  }
  return 0;
}

static int32_t finish_line(qx_cli_sse_reader* reader, ft_err* error) {
  qx_cli_sse_text* line = &reader->line;
  int32_t result = 0;
  if(line->length == 0) {
    result = dispatch_event(reader, error);
  } else if(line->bytes[0] != ':') {
    result = read_field(reader, line->bytes, error);
  }
  empty_text(line);
  return result;
}

void qx_cli_sse_reader_begin(qx_cli_sse_reader* reader,
                             qx_cli_sse_event_function* on_event,
                             void* event_context) {
  memset(reader, 0, sizeof *reader);
  reader->on_event = on_event;
  reader->event_context = event_context;
}

int32_t qx_cli_sse_reader_feed(qx_cli_sse_reader* reader, const uint8_t* bytes,
                               size_t length, ft_err* error) {
  size_t line_start = 0;
  for(size_t at = 0; at < length; at++) {
    char character = (char)bytes[at];
    bool is_line_end = character == '\r' || character == '\n';
    if(is_line_end == false) continue;
    bool is_second_half_of_crlf =
      character == '\n' && reader->was_carriage_return && at == line_start;
    reader->was_carriage_return = character == '\r';
    if(is_second_half_of_crlf == false) {
      if(append_bytes(&reader->line, (const char*)bytes + line_start,
                      at - line_start, error) != 0 ||
         finish_line(reader, error) != 0) {
        return -1;
      }
    }
    line_start = at + 1;
  }
  if(line_start < length) {
    reader->was_carriage_return = false;
    return append_bytes(&reader->line, (const char*)bytes + line_start,
                        length - line_start, error);
  }
  return 0;
}

void qx_cli_sse_reader_end(qx_cli_sse_reader* reader) {
  free_text(&reader->line);
  free_text(&reader->data);
}
