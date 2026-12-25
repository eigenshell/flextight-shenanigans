/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_faulty_list.h"

#include <string.h>

#include "ft_format.h"

#define SCANNER_MARK "# scanner "
#define IGNORED_MARK "# ignored "
#define LINE_READ_BYTES 128

typedef enum {
  LINE_OF_ANYTHING_ELSE,
  LINE_NAMING_THE_SCANNER,
  LINE_WITH_AN_IGNORED_PIXEL,
  LINE_WITH_AN_ADDED_PIXEL
} list_line_kind;

typedef struct list_line {
  list_line_kind kind;
  const char* start;
  size_t length;
  char scanner_id[FT_SCANNER_ID_BYTES + 1];
  ft_defects pixel;
} list_line;

typedef struct list_reader {
  const char* text;
  size_t length;
  size_t position;
} list_reader;

static bool is_id_character(char character) {
  return (character >= '0' && character <= '9') ||
         (character >= 'A' && character <= 'Z') ||
         (character >= 'a' && character <= 'z');
}

static bool starts_with(const char* text, const char* start) {
  return strncmp(text, start, strlen(start)) == 0;
}

static bool is_scanner_id_read(const char* text,
                               char scanner_id[FT_SCANNER_ID_BYTES + 1]) {
  size_t length = 0;
  while(length < FT_SCANNER_ID_BYTES && is_id_character(text[length])) length++;
  if(length != FT_SCANNER_ID_BYTES || is_id_character(text[length])) {
    return false;
  }
  memcpy(scanner_id, text, length);
  scanner_id[length] = '\0';
  return true;
}

static bool is_pixel_read(const char* text, ft_defects* pixel) {
  ft_err error;
  return ft_parse_defects(text, strlen(text), pixel, &error) == 0 &&
         pixel->count == 1;
}

static list_line_kind find_line_kind(const char* text, list_line* line) {
  if(starts_with(text, SCANNER_MARK) &&
     is_scanner_id_read(text + strlen(SCANNER_MARK), line->scanner_id)) {
    return LINE_NAMING_THE_SCANNER;
  }
  if(starts_with(text, IGNORED_MARK) &&
     is_pixel_read(text + strlen(IGNORED_MARK), &line->pixel)) {
    return LINE_WITH_AN_IGNORED_PIXEL;
  }
  if(is_pixel_read(text, &line->pixel)) return LINE_WITH_AN_ADDED_PIXEL;
  return LINE_OF_ANYTHING_ELSE;
}

static bool is_line_read(list_reader* reader, list_line* line) {
  if(reader->position >= reader->length) return false;
  line->start = reader->text + reader->position;
  size_t left = reader->length - reader->position;
  const char* end = memchr(line->start, '\n', left);
  line->length = end == NULL ? left : (size_t)(end - line->start);
  reader->position += line->length + 1;
  char text[LINE_READ_BYTES];
  size_t read = line->length < sizeof text ? line->length : sizeof text - 1;
  memcpy(text, line->start, read);
  text[read] = '\0';
  line->kind = find_line_kind(text, line);
  return true;
}

static void append_pixel_if_room(ft_defects* pixels, const ft_defects* pixel) {
  if(pixels->count == FT_DEFECT_MAP_ENTRIES_MAX) return;
  pixels->ccd_pixel[pixels->count] = pixel->ccd_pixel[0];
  pixels->channel_bits[pixels->count] = pixel->channel_bits[0];
  pixels->count++;
}

int32_t ft_parse_faulty_list(const char* text, size_t length,
                             ft_faulty_list* list_out, ft_err* error) {
  list_out->scanner_id_or_empty[0] = '\0';
  list_out->ignored.count = 0;
  if(ft_parse_defects(text, length, &list_out->added, error) != 0) return -1;
  list_reader reader = {text, length, 0};
  list_line line;
  while(is_line_read(&reader, &line)) {
    if(line.kind == LINE_NAMING_THE_SCANNER) {
      memcpy(list_out->scanner_id_or_empty, line.scanner_id,
             sizeof line.scanner_id);
    }
    if(line.kind == LINE_WITH_AN_IGNORED_PIXEL) {
      append_pixel_if_room(&list_out->ignored, &line.pixel);
    }
  }
  return 0;
}

static bool is_empty(const ft_faulty_list* list) {
  return list->added.count == 0 && list->ignored.count == 0;
}

static bool is_named_after_another(const ft_faulty_list* list,
                                   const char* connected_or_empty) {
  return list->scanner_id_or_empty[0] != '\0' &&
         connected_or_empty[0] != '\0' &&
         strcmp(list->scanner_id_or_empty, connected_or_empty) != 0;
}

bool ft_is_faulty_list_of_another_scanner(
  const ft_faulty_list* list, const char* connected_scanner_id_or_empty) {
  return list->added.count > 0 &&
         is_named_after_another(list, connected_scanner_id_or_empty);
}

bool ft_is_faulty_list_without_its_scanner(const ft_faulty_list* list) {
  return is_empty(list) == false && list->scanner_id_or_empty[0] == '\0';
}

static int32_t append(ft_faulty_list_text* out, const char* bytes,
                      size_t length, ft_err* error) {
  if(length > FT_FAULTY_LIST_BYTES_MAX - out->length) {
    return ft_fail(error, "the list is longer than %d bytes",
                   FT_FAULTY_LIST_BYTES_MAX);
  }
  memcpy(out->text + out->length, bytes, length);
  out->length += length;
  out->text[out->length] = '\0';
  return 0;
}

static int32_t append_pixel(ft_faulty_list_text* out, const char* mark,
                            int32_t ccd_pixel, uint8_t channel_bits,
                            const char* rest, size_t rest_length,
                            ft_err* error) {
  char entry[64];
  ft_format(entry, sizeof entry, "%s%d %s%s%s", mark, (int)ccd_pixel,
            (channel_bits & FT_DEFECT_RED) != 0 ? "r" : "",
            (channel_bits & FT_DEFECT_GREEN) != 0 ? "g" : "",
            (channel_bits & FT_DEFECT_BLUE) != 0 ? "b" : "");
  if(append(out, entry, strlen(entry), error) != 0) return -1;
  if(rest_length > 0) {
    if(append(out, " ", 1, error) != 0) return -1;
    if(append(out, rest, rest_length, error) != 0) return -1;
  }
  return append(out, "\n", 1, error);
}

typedef struct line_editor {
  const ft_faulty_list_change* change;
  bool is_ignored_forgotten;
  uint8_t bits_to_append;
} line_editor;

static int32_t append_line_without_the_bits(ft_faulty_list_text* out,
                                            const list_line* line,
                                            const char* mark, uint8_t bits,
                                            ft_err* error) {
  uint8_t left = (uint8_t)(line->pixel.channel_bits[0] & ~bits);
  if(left == 0) return 0;
  const char* comment =
    memchr(line->start + strlen(mark), '#', line->length - strlen(mark));
  size_t comment_length =
    comment == NULL ? 0 : line->length - (size_t)(comment - line->start);
  return append_pixel(out, mark, line->pixel.ccd_pixel[0], left, comment,
                      comment_length, error);
}

static int32_t append_line_as_it_is(ft_faulty_list_text* out,
                                    const list_line* line, ft_err* error) {
  if(append(out, line->start, line->length, error) != 0) return -1;
  return append(out, "\n", 1, error);
}

static int32_t append_edited_line(ft_faulty_list_text* out,
                                  const list_line* line, line_editor* editor,
                                  ft_err* error) {
  const ft_faulty_list_change* change = editor->change;
  bool is_the_pixel = (line->kind == LINE_WITH_AN_ADDED_PIXEL ||
                       line->kind == LINE_WITH_AN_IGNORED_PIXEL) &&
                      line->pixel.ccd_pixel[0] == change->ccd_pixel;
  switch(line->kind) {
    case LINE_NAMING_THE_SCANNER:
      return 0;
    case LINE_WITH_AN_IGNORED_PIXEL:
      if(editor->is_ignored_forgotten) return 0;
      if(is_the_pixel && change->action == FT_FAULTY_LIST_ADD) {
        return append_line_without_the_bits(out, line, IGNORED_MARK,
                                            change->channel_bits, error);
      }
      if(is_the_pixel && change->action == FT_FAULTY_LIST_IGNORE) {
        editor->bits_to_append &= (uint8_t)~line->pixel.channel_bits[0];
      }
      break;
    case LINE_WITH_AN_ADDED_PIXEL:
      if(is_the_pixel && change->action == FT_FAULTY_LIST_REMOVE) {
        return append_line_without_the_bits(out, line, "", change->channel_bits,
                                            error);
      }
      if(is_the_pixel && change->action == FT_FAULTY_LIST_ADD) {
        editor->bits_to_append &= (uint8_t)~line->pixel.channel_bits[0];
      }
      break;
    case LINE_OF_ANYTHING_ELSE:
      break;
  }
  return append_line_as_it_is(out, line, error);
}

static int32_t append_new_pixel(ft_faulty_list_text* out,
                                const line_editor* editor, ft_err* error) {
  if(editor->bits_to_append == 0) return 0;
  switch(editor->change->action) {
    case FT_FAULTY_LIST_ADD:
      return append_pixel(out, "", editor->change->ccd_pixel,
                          editor->bits_to_append, NULL, 0, error);
    case FT_FAULTY_LIST_IGNORE:
      return append_pixel(out, IGNORED_MARK, editor->change->ccd_pixel,
                          editor->bits_to_append, NULL, 0, error);
    case FT_FAULTY_LIST_REMOVE:
      break;
  }
  return 0;
}

static int32_t append_scanner(ft_faulty_list_text* out, const char* scanner_id,
                              ft_err* error) {
  if(append(out, SCANNER_MARK, strlen(SCANNER_MARK), error) != 0) return -1;
  if(append(out, scanner_id, strlen(scanner_id), error) != 0) return -1;
  return append(out, "\n", 1, error);
}

static int32_t append_edited_lines(const char* text, size_t length,
                                   line_editor* editor,
                                   ft_faulty_list_text* out, ft_err* error) {
  out->length = 0;
  out->text[0] = '\0';
  list_reader reader = {text, length, 0};
  list_line line;
  while(is_line_read(&reader, &line)) {
    if(append_edited_line(out, &line, editor, error) != 0) return -1;
  }
  return append_new_pixel(out, editor, error);
}

static int32_t check_change(const ft_faulty_list* list, bool is_of_another,
                            const ft_faulty_list_change* change,
                            ft_err* error) {
  if(change->channel_bits == 0 || change->channel_bits > FT_DEFECT_ALL) {
    return ft_fail(error, "choose red, green or blue");
  }
  if(change->action == FT_FAULTY_LIST_REMOVE) return 0;
  if(is_of_another) {
    return ft_fail(error, "the list belongs to scanner %s",
                   list->scanner_id_or_empty);
  }
  if(change->ccd_pixel < FT_FAULTY_LIST_LOWEST_PIXEL ||
     change->ccd_pixel > FT_FAULTY_LIST_HIGHEST_PIXEL) {
    return ft_fail(error, "a CCD pixel is a number from %d to %d",
                   FT_FAULTY_LIST_LOWEST_PIXEL, FT_FAULTY_LIST_HIGHEST_PIXEL);
  }
  if(change->action == FT_FAULTY_LIST_IGNORE &&
     list->ignored.count == FT_DEFECT_MAP_ENTRIES_MAX) {
    return ft_fail(error, "%d pixels are ignored already",
                   FT_DEFECT_MAP_ENTRIES_MAX);
  }
  return 0;
}

int32_t ft_change_faulty_list(const char* text, size_t length,
                              const char* connected_or_empty,
                              const ft_faulty_list_change* change,
                              ft_faulty_list_text* out, ft_err* error) {
  ft_faulty_list before;
  if(ft_parse_faulty_list(text, length, &before, error) != 0) return -1;
  bool is_of_another =
    ft_is_faulty_list_of_another_scanner(&before, connected_or_empty);
  if(check_change(&before, is_of_another, change, error) != 0) return -1;
  line_editor editor = {change,
                        is_of_another == false &&
                          is_named_after_another(&before, connected_or_empty),
                        change->channel_bits};
  if(append_edited_lines(text, length, &editor, out, error) != 0) return -1;

  ft_faulty_list after;
  if(ft_parse_faulty_list(out->text, out->length, &after, error) != 0) {
    return -1;
  }
  const char* owner = is_of_another || connected_or_empty[0] == '\0'
                        ? before.scanner_id_or_empty
                        : connected_or_empty;
  if(is_empty(&after) || owner[0] == '\0') return 0;
  return append_scanner(out, owner, error);
}

size_t ft_append_scanner_to_faulty_list(const char* text, size_t length,
                                        const char* scanner_id,
                                        char* named_out) {
  if(length > 0) memcpy(named_out, text, length);
  bool is_last_line_ended = length == 0 || text[length - 1] == '\n';
  ft_format(named_out + length, FT_FAULTY_LIST_SCANNER_MARK_BYTES,
            "%s" SCANNER_MARK "%s\n", is_last_line_ended ? "" : "\n",
            scanner_id);
  return length + strlen(named_out + length);
}
