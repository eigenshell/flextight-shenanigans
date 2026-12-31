/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_faulty_pixels.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ft_format.h"

#define CHANNELS 3
#define CHANNEL_START_BYTES_MAX 8
#define FAULTY_PIXEL_VALUE "+999"
#define ADDED_TO_THE_SCANNERS_OWN "added"
#define NO_CHANNEL_YET -1
#define FARTHEST_FAULTY_PIXEL_BOUND 100000000
#define DEFECT_MAP_CCD_PIXEL_MAX 65535
#define TABLE_HEADER_LINE "Faul Pixs\n"
#define CHANNEL_MARKER_LINE "100\t0\n"

typedef enum {
  LINE_WITHOUT_A_FAULTY_PIXEL,
  LINE_STARTING_A_CHANNEL,
  LINE_WITH_A_FAULTY_PIXEL
} table_line;

typedef enum { EVERY_PIXEL, ONLY_THE_SCANNERS_OWN } wanted_pixels;

typedef struct table_reader {
  const char* text;
  size_t length;
  size_t position;
  bool is_past_header;
  int32_t channel;
  int32_t faulty_pixel;
  bool is_faulty_pixel_added;
} table_reader;

static bool read_number_and_word(const char* line, long* number,
                                 char word[16]) {
  const char* at = line;
  while(*at == ' ' || *at == '\t') at++;
  bool is_negative = *at == '-';
  if(*at == '-' || *at == '+') at++;
  if(*at < '0' || *at > '9') return false;
  long value = 0;
  while(*at >= '0' && *at <= '9') {
    if(value < FARTHEST_FAULTY_PIXEL_BOUND) value = value * 10 + (*at - '0');
    at++;
  }
  *number = is_negative ? -value : value;
  while(*at == ' ' || *at == '\t') at++;
  size_t length = 0;
  while(
    at[length] != 0 && at[length] != ' ' && at[length] != '\t' && length < 15) {
    word[length] = at[length];
    length++;
  }
  word[length] = 0;
  return length > 0;
}

static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static size_t find_farthest_line_end(const table_reader* reader) {
  size_t bytes_left = reader->length - reader->position;
  size_t channel_end = reader->position + (bytes_left < CHANNEL_START_BYTES_MAX
                                             ? bytes_left
                                             : CHANNEL_START_BYTES_MAX);
  size_t at = reader->position;
  while(at < channel_end && reader->text[at] == ' ') at++;
  size_t first_digit = at;
  while(at < channel_end && is_digit(reader->text[at])) at++;
  if(at == first_digit || at == channel_end || reader->text[at] != '\t') {
    return reader->length;
  }
  at++;
  while(at < channel_end && reader->text[at] == ' ') at++;
  bool is_second_number_unsigned =
    at < channel_end && is_digit(reader->text[at]);
  return is_second_number_unsigned ? channel_end : reader->length;
}

static void copy_table_line_cut_to_fit(table_reader* reader, char* line,
                                       size_t line_capacity) {
  size_t line_length = 0;
  size_t farthest_end = find_farthest_line_end(reader);
  while(reader->position < farthest_end &&
        reader->text[reader->position] != '\n' &&
        reader->text[reader->position] != '\r' &&
        reader->text[reader->position] != '\0') {
    if(line_length < line_capacity - 1) {
      line[line_length] = reader->text[reader->position];
      line_length++;
    }
    reader->position++;
  }
  if(reader->position < farthest_end) reader->position++;
  line[line_length] = '\0';
}

static table_reader start_reading(const char* text, size_t length) {
  table_reader reader = {text, length, 0, false, NO_CHANNEL_YET, 0, false};
  return reader;
}

static bool is_table_left(const table_reader* reader) {
  return reader->position < reader->length;
}

static table_line read_table_line(table_reader* reader) {
  char line[64];
  char word[16];
  long pixel;
  copy_table_line_cut_to_fit(reader, line, sizeof line);
  if(reader->is_past_header == false) {
    reader->is_past_header = true;
    return LINE_WITHOUT_A_FAULTY_PIXEL;
  }
  if(read_number_and_word(line, &pixel, word) == false) {
    return LINE_WITHOUT_A_FAULTY_PIXEL;
  }
  if(is_digit(word[0])) {
    if(reader->channel < CHANNELS) reader->channel++;
    return LINE_STARTING_A_CHANNEL;
  }
  bool is_faulty = reader->channel >= 0 &&
                   reader->channel < CHANNELS &&
                   strcmp(word, FAULTY_PIXEL_VALUE) == 0;
  if(is_faulty == false) return LINE_WITHOUT_A_FAULTY_PIXEL;
  reader->faulty_pixel = (int32_t)pixel;
  reader->is_faulty_pixel_added =
    strstr(line, ADDED_TO_THE_SCANNERS_OWN) != NULL;
  return LINE_WITH_A_FAULTY_PIXEL;
}

static uint32_t parse_table(const char* faul_pixs_text,
                            size_t text_length_bytes, wanted_pixels wanted,
                            ft_faulty_pixels* faulty_out) {
  uint32_t* count = faulty_out->count_per_channel;
  count[0] = 0;
  count[1] = 0;
  count[2] = 0;
  table_reader reader = start_reading(faul_pixs_text, text_length_bytes);
  while(is_table_left(&reader)) {
    if(read_table_line(&reader) != LINE_WITH_A_FAULTY_PIXEL) continue;
    if(wanted == ONLY_THE_SCANNERS_OWN && reader.is_faulty_pixel_added) {
      continue;
    }
    int32_t channel = reader.channel;
    if(count[channel] == FT_FAULTY_PIXELS_PER_CHANNEL_MAX) continue;
    faulty_out->ccd_pixels[channel][count[channel]] = reader.faulty_pixel;
    count[channel]++;
  }
  return count[0] + count[1] + count[2];
}

uint32_t ft_parse_faulty_pixels(const char* faul_pixs_text,
                                size_t text_length_bytes,
                                ft_faulty_pixels* faulty_out) {
  return parse_table(faul_pixs_text, text_length_bytes, EVERY_PIXEL,
                     faulty_out);
}

uint32_t ft_parse_scanners_own_faulty_pixels(const char* faul_pixs_text,
                                             size_t text_length_bytes,
                                             ft_faulty_pixels* faulty_out) {
  return parse_table(faul_pixs_text, text_length_bytes, ONLY_THE_SCANNERS_OWN,
                     faulty_out);
}

uint32_t ft_count_faulty_pixels_without_room(const char* faul_pixs_text,
                                             size_t text_length_bytes) {
  uint32_t count_per_channel[CHANNELS] = {0};
  uint32_t without_room = 0;
  table_reader reader = start_reading(faul_pixs_text, text_length_bytes);
  while(is_table_left(&reader)) {
    if(read_table_line(&reader) != LINE_WITH_A_FAULTY_PIXEL) continue;
    uint32_t* count = &count_per_channel[reader.channel];
    (*count)++;
    if(*count > FT_FAULTY_PIXELS_PER_CHANNEL_MAX) without_room++;
  }
  return without_room;
}

static void copy_list_line_cut_to_fit(const char* text, size_t text_length,
                                      size_t* position, char* line,
                                      size_t line_capacity) {
  size_t line_length = 0;
  while(*position < text_length && text[*position] != '\n') {
    if(line_length < line_capacity - 1) {
      line[line_length] = text[*position];
      line_length++;
    }
    (*position)++;
  }
  (*position)++;
  line[line_length] = '\0';
}

int32_t ft_parse_defects(const char* text, size_t text_length_bytes,
                         ft_defects* defects_out, ft_err* error) {
  ft_defects* defects = defects_out;
  size_t position = 0;
  uint32_t line_number = 0;
  defects->count = 0;
  while(position < text_length_bytes) {
    char line[128];
    copy_list_line_cut_to_fit(text, text_length_bytes, &position, line,
                              sizeof line);
    line_number++;

    char* hash = strchr(line, '#');
    if(hash != NULL) *hash = '\0';
    char* cursor = line;
    while(isspace((unsigned char)*cursor)) cursor++;
    if(*cursor == '\0') continue;

    char* end;
    long ccd_pixel = strtol(cursor, &end, 10);
    if(end == cursor || ccd_pixel < 0 || ccd_pixel > DEFECT_MAP_CCD_PIXEL_MAX) {
      return ft_fail(error, "faulty file line %u: expected a CCD pixel",
                     (unsigned)line_number);
    }
    uint8_t channels = 0;
    for(cursor = end; *cursor != '\0'; cursor++) {
      int letter = tolower((unsigned char)*cursor);
      if(letter == 'r') {
        channels |= FT_DEFECT_RED;
      } else if(letter == 'g') {
        channels |= FT_DEFECT_GREEN;
      } else if(letter == 'b') {
        channels |= FT_DEFECT_BLUE;
      } else if(isspace(letter) == 0 && letter != ',') {
        return ft_fail(error,
                       "faulty file line %u: channel '%c' is not r, g or b",
                       (unsigned)line_number, *cursor);
      }
    }
    if(defects->count == FT_DEFECT_MAP_ENTRIES_MAX) {
      return ft_fail(error, "faulty file line %u: more than %d pixels",
                     (unsigned)line_number, FT_DEFECT_MAP_ENTRIES_MAX);
    }
    defects->ccd_pixel[defects->count] = (int32_t)ccd_pixel;
    defects->channel_bits[defects->count] =
      channels != 0 ? channels : FT_DEFECT_ALL;
    defects->count++;
  }
  return 0;
}

typedef struct table_writer {
  char* text;
  size_t length;
} table_writer;

static void append_bytes(table_writer* table, const char* bytes, size_t count) {
  if(count > 0) memcpy(table->text + table->length, bytes, count);
  table->length += count;
}

static void append_text(table_writer* table, const char* text) {
  append_bytes(table, text, strlen(text));
}

static bool is_line_ended(const table_writer* table) {
  char last = table->text[table->length - 1];
  return last == '\n' || last == '\r' || last == '\0';
}

static bool is_listed(const ft_faulty_pixels* faulty, uint32_t channel,
                      int32_t ccd_pixel) {
  for(uint32_t index = 0; index < faulty->count_per_channel[channel]; index++) {
    if(faulty->ccd_pixels[channel][index] == ccd_pixel) return true;
  }
  return false;
}

static uint32_t append_defects_of_channel(table_writer* table,
                                          const ft_defects* defects,
                                          uint32_t channel,
                                          ft_faulty_pixels* listed) {
  uint32_t without_room = 0;
  for(uint32_t index = 0; index < defects->count; index++) {
    int32_t ccd_pixel = defects->ccd_pixel[index];
    if((defects->channel_bits[index] & (1u << channel)) == 0) continue;
    if(is_listed(listed, channel, ccd_pixel)) continue;
    uint32_t* count = &listed->count_per_channel[channel];
    if(*count == FT_FAULTY_PIXELS_PER_CHANNEL_MAX) {
      without_room++;
      continue;
    }
    listed->ccd_pixels[channel][*count] = ccd_pixel;
    (*count)++;
    char entry[sizeof FT_FAULTY_TABLE_LONGEST_ENTRY];
    ft_format(entry, sizeof entry,
              "%d\t" FAULTY_PIXEL_VALUE "\t" ADDED_TO_THE_SCANNERS_OWN "\n",
              (int)ccd_pixel);
    if(is_line_ended(table) == false) append_text(table, "\n");
    append_text(table, entry);
  }
  return without_room;
}

uint32_t ft_add_defects_to_faulty_table(const char* faul_pixs_text_or_null,
                                        size_t text_length_bytes,
                                        const ft_defects* defects,
                                        char* table_out,
                                        size_t* table_length_out) {
  table_writer table = {table_out, 0};
  ft_faulty_pixels listed;
  ft_parse_faulty_pixels(faul_pixs_text_or_null, text_length_bytes, &listed);
  table_reader reader =
    start_reading(faul_pixs_text_or_null, text_length_bytes);
  uint32_t without_room = 0;
  int32_t channels_done = 0;
  while(is_table_left(&reader)) {
    size_t line_start = reader.position;
    table_line line = read_table_line(&reader);
    append_bytes(&table, reader.text + line_start,
                 reader.position - line_start);
    if(line == LINE_STARTING_A_CHANNEL && channels_done < CHANNELS) {
      without_room += append_defects_of_channel(
        &table, defects, (uint32_t)channels_done, &listed);
      channels_done++;
    }
  }
  if(defects->count > 0 && channels_done < CHANNELS) {
    append_text(&table, text_length_bytes == 0 ? TABLE_HEADER_LINE : "\n");
  }
  while(defects->count > 0 && channels_done < CHANNELS) {
    append_text(&table, CHANNEL_MARKER_LINE);
    without_room += append_defects_of_channel(&table, defects,
                                              (uint32_t)channels_done, &listed);
    channels_done++;
  }
  *table_length_out = table.length;
  return without_room;
}
