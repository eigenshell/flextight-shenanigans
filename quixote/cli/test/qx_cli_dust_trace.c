/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ft_sha256.h"
#include "ftweb.h"
#include "qx_dust_gpu.h"

#define MOST_OBJECTS 4096
#define MOST_PIPELINES 16
#define MOST_CREATED 4096
#define LAST_SAMPLE_PAD_BYTES 2
#define NOT_YET_USED (-1)
#define CHECK_BEFORE_THE_GPU_OPENS 1
#define CLEAN 0
#define BYTES_PER_SAMPLE 2
#define SAMPLES_PER_PIXEL 3

typedef struct growing_text {
  char* text;
  size_t length;
  size_t room;
} growing_text;

typedef enum fake_kind { FAKE_NONE, FAKE_BUFFER, FAKE_BIND_GROUP } fake_kind;

typedef struct fake_object {
  fake_kind kind;
  int32_t first_use;
  int32_t shader;
  uint32_t group_number;
} fake_object;

typedef struct created_buffer {
  uint64_t size_bytes;
  uint32_t usage_bits;
} created_buffer;

typedef struct dust_case {
  int32_t columns;
  int32_t rows;
  double ppi;
  int32_t band_rows;
} dust_case;

static const dust_case PAGE_TEST_CASES[] = {{1100, 1300, 3000, 100},
                                            {65, 65, 525, 65}};

static struct {
  fake_object objects[MOST_OBJECTS];
  uint32_t next_object;
  const char* shader_names[MOST_PIPELINES];
  uint32_t shader_count;
  int32_t first_uses;
  uint32_t groups;
  uint32_t reads;
  growing_text trace;
  bool has_entry;
  growing_text commands;
  bool has_command;
  bool has_encoder;
  bool is_pass_open;
  created_buffer created[MOST_CREATED];
  uint32_t created_count;
  uint32_t submits;
  uint32_t binds;
} fake = {.next_object = 1};

#ifdef __GNUC__
__attribute__((format(printf, 2, 3)))
#endif
static void append_format(growing_text* out, const char* format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int wanted = vsnprintf(NULL, 0, format, arguments);
  va_end(arguments);
  if(wanted < 0) abort();
  if(out->length + (size_t)wanted + 1 > out->room) {
    size_t room = 2 * (out->length + (size_t)wanted + 1);
    char* grown = realloc(out->text, room);
    if(grown == NULL) abort();
    out->text = grown;
    out->room = room;
  }
  va_start(arguments, format);
  vsnprintf(out->text + out->length, out->room - out->length, format,
            arguments);
  va_end(arguments);
  out->length += (size_t)wanted;
}

static void append_text(growing_text* out, const char* text) {
  append_format(out, "%s", text);
}

static int32_t first_use_of(uint32_t id) {
  fake_object* object = &fake.objects[id];
  if(object->first_use == NOT_YET_USED) object->first_use = fake.first_uses++;
  return object->first_use;
}

static void begin_trace_entry(void) {
  append_text(&fake.trace, fake.has_entry ? ",[" : "[");
  fake.has_entry = true;
}

static void begin_command(void) {
  append_text(&fake.commands, fake.has_command ? ",[" : "[");
  fake.has_command = true;
}

static void append_hex_sha256(growing_text* out, const uint8_t* bytes,
                              size_t length) {
  ft_sha256_state state;
  uint8_t digest[FT_SHA256_DIGEST_BYTES];
  ft_sha256_begin(&state);
  ft_sha256_add(&state, bytes, length);
  ft_sha256_end(&state, digest);
  for(uint32_t index = 0; index < FT_SHA256_DIGEST_BYTES; index++) {
    append_format(out, "%02x", digest[index]);
  }
}

uint32_t qx_dust_gpu_buffer(size_t size_bytes, uint32_t usage_bits) {
  uint32_t id = fake.next_object++;
  fake.objects[id] = (fake_object){FAKE_BUFFER, NOT_YET_USED, 0, 0};
  fake.created[fake.created_count++] =
    (created_buffer){(uint64_t)size_bytes, usage_bits};
  return id;
}

void qx_dust_gpu_write(uint32_t buffer, size_t offset_bytes, const void* bytes,
                       size_t length_bytes) {
  int32_t used = first_use_of(buffer);
  begin_trace_entry();
  append_format(&fake.trace, "\"write\",%d,%lu,%lu,\"", (int)used,
                (unsigned long)offset_bytes, (unsigned long)length_bytes);
  append_hex_sha256(&fake.trace, bytes, length_bytes - LAST_SAMPLE_PAD_BYTES);
  append_text(&fake.trace, "\"]");
}

static int32_t shader_of(const char* pipeline_name) {
  for(uint32_t index = 0; index < fake.shader_count; index++) {
    if(strcmp(fake.shader_names[index], pipeline_name) == 0) {
      return (int32_t)index;
    }
  }
  fake.shader_names[fake.shader_count] = pipeline_name;
  return (int32_t)fake.shader_count++;
}

uint32_t qx_dust_gpu_bind(const char* pipeline_name, uint32_t uniform_buffer,
                          size_t uniform_offset_bytes,
                          size_t uniform_length_bytes,
                          const uint32_t* storage_buffers,
                          uint32_t storage_buffer_count) {
  int32_t shader = shader_of(pipeline_name);
  begin_trace_entry();
  append_format(&fake.trace, "\"bind\",%d,[[0,%d,%lu,%lu]", (int)shader,
                (int)first_use_of(uniform_buffer),
                (unsigned long)uniform_offset_bytes,
                (unsigned long)uniform_length_bytes);
  for(uint32_t index = 0; index < storage_buffer_count; index++) {
    append_format(&fake.trace, ",[%u,%d,0,0]", (unsigned)(index + 1),
                  (int)first_use_of(storage_buffers[index]));
  }
  append_text(&fake.trace, "]]");
  fake.binds++;
  uint32_t id = fake.next_object++;
  fake.objects[id] =
    (fake_object){FAKE_BIND_GROUP, NOT_YET_USED, shader, fake.groups++};
  return id;
}

void qx_dust_gpu_dispatch(uint32_t bind_group, uint32_t workgroups_x,
                          uint32_t workgroups_y, uint32_t workgroups_z) {
  const fake_object* bound = &fake.objects[bind_group];
  fake.has_encoder = true;
  fake.is_pass_open = true;
  begin_command();
  append_format(&fake.commands, "\"pipeline\",%d]", (int)bound->shader);
  begin_command();
  append_format(&fake.commands, "\"group\",%u]", (unsigned)bound->group_number);
  begin_command();
  append_format(&fake.commands, "\"dispatch\",%u,%u,%u]",
                (unsigned)workgroups_x, (unsigned)workgroups_y,
                (unsigned)workgroups_z);
}

static void end_the_pass(void) {
  if(fake.is_pass_open == false) return;
  fake.is_pass_open = false;
  begin_command();
  append_text(&fake.commands, "\"end\"]");
}

void qx_dust_gpu_copy(uint32_t from_buffer, size_t from_offset_bytes,
                      uint32_t to_buffer, size_t to_offset_bytes,
                      size_t length_bytes) {
  end_the_pass();
  fake.has_encoder = true;
  int32_t from = first_use_of(from_buffer);
  int32_t to = first_use_of(to_buffer);
  begin_command();
  append_format(&fake.commands, "\"copy\",%d,%lu,%d,%lu,%lu]", (int)from,
                (unsigned long)from_offset_bytes, (int)to,
                (unsigned long)to_offset_bytes, (unsigned long)length_bytes);
}

void qx_dust_gpu_submit(void) {
  end_the_pass();
  if(fake.has_encoder == false) return;
  begin_trace_entry();
  append_format(&fake.trace, "\"submit\",[%s]]",
                fake.commands.text != NULL ? fake.commands.text : "");
  fake.commands.length = 0;
  if(fake.commands.text != NULL) fake.commands.text[0] = '\0';
  fake.has_command = false;
  fake.has_encoder = false;
  fake.submits++;
}

int32_t qx_dust_gpu_read(uint32_t map_read_buffer, size_t length_bytes,
                         void* into) {
  begin_trace_entry();
  append_format(&fake.trace, "\"map\",%d,0,%lu]",
                (int)first_use_of(map_read_buffer),
                (unsigned long)length_bytes);
  uint8_t* bytes = into;
  for(size_t at = 0; at < length_bytes; at++) {
    bytes[at] = (uint8_t)((fake.reads * 31 + at * 7 + (at >> 8)) & 255);
  }
  fake.reads++;
  return 0;
}

void qx_dust_gpu_release(uint32_t buffer_or_bind_group) {
  fake_object* object = &fake.objects[buffer_or_bind_group];
  if(object->kind == FAKE_BUFFER) {
    begin_trace_entry();
    append_text(&fake.trace, "\"destroy\"]");
  }
  object->kind = FAKE_NONE;
}

static uint8_t* read_whole_file(const char* path, size_t* length) {
  FILE* file = fopen(path, "rb");
  if(file == NULL || fseek(file, 0, SEEK_END) != 0) return NULL;
  long size = ftell(file);
  uint8_t* bytes = size > 0 ? malloc((size_t)size) : NULL;
  bool is_read = bytes != NULL &&
                 fseek(file, 0, SEEK_SET) == 0 &&
                 fread(bytes, 1, (size_t)size, file) == (size_t)size;
  fclose(file);
  if(is_read == false) {
    free(bytes);
    return NULL;
  }
  *length = (size_t)size;
  return bytes;
}

static uint8_t* samples_as_the_page_test_makes_them(const dust_case* c,
                                                    uint32_t nth) {
  size_t count = (size_t)c->columns * c->rows * SAMPLES_PER_PIXEL;
  uint8_t* bytes = malloc(count * BYTES_PER_SAMPLE);
  uint32_t x = nth + 1;
  for(size_t index = 0; bytes != NULL && index < count; index++) {
    x = x * 1664525u + 1013904223u;
    uint32_t sample = 2000 + (x >> 16) % 50000;
    bytes[BYTES_PER_SAMPLE * index] = (uint8_t)(sample & 0xff);
    bytes[BYTES_PER_SAMPLE * index + 1] = (uint8_t)(sample >> 8);
  }
  return bytes;
}

static int32_t clean_one_case(ftw* engine, const dust_case* c, uint32_t nth,
                              const uint8_t* dust_bin, size_t dust_bin_bytes) {
  if(ftw_dust_begin(engine, c->columns, c->rows, c->ppi,
                    CHECK_BEFORE_THE_GPU_OPENS) < 0) {
    return -1;
  }
  if(nth == 0 && ftw_dust_open(engine, dust_bin, dust_bin_bytes) < 0) {
    return -1;
  }
  int handle = ftw_dust_begin(engine, c->columns, c->rows, c->ppi, CLEAN);
  uint8_t* bytes = samples_as_the_page_test_makes_them(c, nth);
  size_t row_bytes = (size_t)c->columns * BYTES_PER_SAMPLE * SAMPLES_PER_PIXEL;
  int32_t result = handle > 0 && bytes != NULL ? 0 : -1;
  for(int32_t row = 0; result == 0 && row < c->rows; row += c->band_rows) {
    int32_t count = c->rows - row < c->band_rows ? c->rows - row : c->band_rows;
    if(ftw_dust_rows(engine, handle, bytes + (size_t)row * row_bytes,
                     (size_t)count * row_bytes) < 0) {
      result = -1;
    }
  }
  if(handle > 0 && ftw_dust_end(engine, handle) < 0) result = -1;
  free(bytes);
  return result;
}

static int compare_created(const void* left_pointer,
                           const void* right_pointer) {
  const created_buffer* left = left_pointer;
  const created_buffer* right = right_pointer;
  if(left->size_bytes != right->size_bytes) {
    return left->size_bytes < right->size_bytes ? -1 : 1;
  }
  if(left->usage_bits != right->usage_bits) {
    return left->usage_bits < right->usage_bits ? -1 : 1;
  }
  return 0;
}

static void print_sha256_of_text(const char* key, const char* text) {
  printf("\"%s\":\"", key);
  growing_text hex = {NULL, 0, 0};
  append_hex_sha256(&hex, (const uint8_t*)text, strlen(text));
  printf("%s\"", hex.text);
  free(hex.text);
}

int main(int argc, char** argv) {
  size_t dust_bin_bytes = 0;
  uint8_t* dust_bin =
    argc == 2 ? read_whole_file(argv[1], &dust_bin_bytes) : NULL;
  if(dust_bin == NULL) {
    fprintf(stderr, "usage: qx_cli_dust_trace DUST_BIN\n");
    return 2;
  }
  ftw* engine = ftw_new();
  for(uint32_t nth = 0;
      nth < sizeof PAGE_TEST_CASES / sizeof PAGE_TEST_CASES[0]; nth++) {
    if(clean_one_case(engine, &PAGE_TEST_CASES[nth], nth, dust_bin,
                      dust_bin_bytes) != 0) {
      fprintf(stderr, "case %u: %s\n", (unsigned)nth, ftw_error(engine));
      return 1;
    }
  }
  growing_text trace = {NULL, 0, 0};
  append_text(&trace, "[");
  append_text(&trace, fake.trace.text != NULL ? fake.trace.text : "");
  append_text(&trace, "]");
  qsort(fake.created, fake.created_count, sizeof fake.created[0],
        compare_created);
  growing_text created = {NULL, 0, 0};
  append_text(&created, "[");
  for(uint32_t index = 0; index < fake.created_count; index++) {
    append_format(&created, "%s[%lu,%u]", index > 0 ? "," : "",
                  (unsigned long)fake.created[index].size_bytes,
                  (unsigned)fake.created[index].usage_bits);
  }
  append_text(&created, "]");
  printf("{");
  print_sha256_of_text("trace", trace.text);
  printf(",");
  print_sha256_of_text("created", created.text);
  printf(",\"submits\":%u,\"binds\":%u}\n", (unsigned)fake.submits,
         (unsigned)fake.binds);
  free(trace.text);
  free(created.text);
  free(fake.trace.text);
  free(fake.commands.text);
  free(dust_bin);
  ftw_free(engine);
  return 0;
}
