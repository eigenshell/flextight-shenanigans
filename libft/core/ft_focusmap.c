/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focusmap.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft.h"

/* a line's words at most: a cell's seven, and one more to see too many */
#define WORDS_MAX 8
/* a date's bounds, YYYYMMDD */
#define DATE_MIN 20000101
#define DATE_MAX 99991231

/* the header the formatter writes */
static const char HEADER[] =
  "# focusmap 1\n# holder scale block offset conf date\n";
/* the first line's start; the version follows */
static const char MAGIC[] = "# focusmap ";

/* One word of a line: where it starts and how long it is. */
typedef struct word {
  const char* at;
  size_t length;
} word;

/* What one line is. */
typedef enum line_kind {
  /* empty, white space or a '#' comment */
  LINE_BLANK,
  /* a cell */
  LINE_CELL,
  /* "<holder> <scale> <block> -": the cell deleted (a PUT only) */
  LINE_DELETE,
  /* none of these */
  LINE_BAD
} line_kind;

int32_t ft_get_focusmap_bucket(double ppi, int32_t bin) {
  return (int32_t)(ppi * bin / 50 + 0.5) * 50;
}

int32_t ft_get_focusmap_block(double y_mm) {
  if(!(y_mm >= 0) || !isfinite(y_mm)) return -1;
  double block = floor(y_mm / FT_FOCUSMAP_BLOCK_MM);
  if(block > FT_FOCUSMAP_BLOCK_MAX) return -1;
  return (int32_t)block;
}

static bool is_id_character(char c) {
  return (c >= 'A' && c <= 'Z') ||
         (c >= 'a' && c <= 'z') ||
         (c >= '0' && c <= '9') ||
         c == '.' ||
         c == '_' ||
         c == '-';
}

static bool is_holder_word(const char* at, size_t length) {
  if(length == 0 || length >= FT_FOCUSMAP_HOLDER_MAX) return false;
  for(size_t index = 0; index < length; index++) {
    if(!is_id_character(at[index])) return false;
  }
  return true;
}

bool ft_is_focusmap_holder(const char* id) {
  if(id == NULL) return false;
  return is_holder_word(id, strlen(id));
}

/* w as a decimal whole number in -max..max ('-' only when is_signed);
 * false when it is not one */
static bool read_integer(const word* w, bool is_signed, int64_t max,
                         int64_t* value) {
  size_t index = 0;
  bool is_negative = false;
  int64_t v = 0;
  if(is_signed && w->length > 0 && w->at[0] == '-') {
    is_negative = true;
    index = 1;
  }
  if(index == w->length) return false;
  for(; index < w->length; index++) {
    char c = w->at[index];
    if(c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
    if(v > max) return false;
  }
  *value = is_negative ? -v : v;
  return true;
}

static bool is_word(const word* w, const char* text) {
  size_t length = strlen(text);
  return w->length == length && memcmp(w->at, text, length) == 0;
}

static bool is_date(int64_t date) {
  int64_t month = date / 100 % 100, day = date % 100;
  return date >= DATE_MIN &&
         date <= DATE_MAX &&
         month >= 1 &&
         month <= 12 &&
         day >= 1 &&
         day <= 31;
}

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

/* the words of line (length bytes, no '\n'); WORDS_MAX + 1: too many */
static uint32_t split_words(const char* line, size_t length,
                            word words[WORDS_MAX]) {
  uint32_t count = 0;
  size_t index = 0;
  while(index < length) {
    while(index < length && is_space(line[index])) index++;
    if(index == length) break;
    size_t start = index;
    while(index < length && !is_space(line[index])) index++;
    if(count == WORDS_MAX) return WORDS_MAX + 1;
    words[count].at = line + start;
    words[count].length = index - start;
    count++;
  }
  return count;
}

/* One line (no '\n'): a cell, or a delete's key, into *cell; *why for a
 * bad one. */
static line_kind parse_line(const char* line, size_t length,
                            ft_focusmap_cell* cell, const char** why) {
  word words[WORDS_MAX];
  uint32_t count = split_words(line, length, words);
  int64_t bucket, block, offset, conf, date;
  if(count == 0 || words[0].at[0] == '#') return LINE_BLANK;
  memset(cell, 0, sizeof *cell);
  if(count != 4 && count != 6 && count != 7) {
    *why = "a cell is: holder scale block offset conf date [suspect]";
    return LINE_BAD;
  }
  if(!is_holder_word(words[0].at, words[0].length)) {
    *why = "holder: 1..31 of A-Z a-z 0-9 . _ -";
    return LINE_BAD;
  }
  memcpy(cell->holder, words[0].at, words[0].length);
  if(!read_integer(&words[1], false, FT_FOCUSMAP_BUCKET_MAX, &bucket) ||
     bucket == 0 ||
     bucket % 50 != 0) {
    *why = "scale: a multiple of 50, 50..99950";
    return LINE_BAD;
  }
  if(!read_integer(&words[2], false, FT_FOCUSMAP_BLOCK_MAX, &block)) {
    *why = "block: a whole number 0..999";
    return LINE_BAD;
  }
  cell->bucket = (int32_t)bucket;
  cell->block = (int32_t)block;
  if(count == 4) {
    if(is_word(&words[3], "-")) return LINE_DELETE;
    *why = "a delete is: holder scale block -";
    return LINE_BAD;
  }
  if(!read_integer(&words[3], true, FT_FOCUSMAP_OFFSET_MAX, &offset)) {
    *why = "offset: a whole number of steps, -999999..999999";
    return LINE_BAD;
  }
  if(!read_integer(&words[4], false, FT_FOCUSMAP_CONF_MAX, &conf)) {
    *why = "conf: a whole number 0..9999";
    return LINE_BAD;
  }
  if(!read_integer(&words[5], false, DATE_MAX, &date) || !is_date(date)) {
    *why = "date: YYYYMMDD";
    return LINE_BAD;
  }
  if(count == 7 && !is_word(&words[6], "suspect")) {
    *why = "only suspect may follow the date";
    return LINE_BAD;
  }
  cell->offset = offset;
  cell->conf = (uint32_t)conf;
  cell->date = (uint32_t)date;
  cell->is_suspect = count == 7 || conf == 0;
  return LINE_CELL;
}

/* the next line of text from *at (its start and length, no '\n');
 * false at the end */
static bool next_line(const char* text, size_t length, size_t* at,
                      const char** line, size_t* line_length) {
  if(*at >= length) return false;
  const char* start = text + *at;
  const char* newline = memchr(start, '\n', length - *at);
  size_t n = newline != NULL ? (size_t)(newline - start) : length - *at;
  *line = start;
  *line_length = n;
  *at += n + 1;
  return true;
}

static int compare_key(const ft_focusmap_cell* cell, const char* holder,
                       int32_t bucket, int32_t block) {
  int order = strcmp(cell->holder, holder);
  if(order != 0) return order;
  if(cell->bucket != bucket) return cell->bucket < bucket ? -1 : 1;
  if(cell->block != block) return cell->block < block ? -1 : 1;
  return 0;
}

/* where the key is (*is_found), or where it would go in key order */
static uint32_t locate(const ft_focusmap* map, const char* holder,
                       int32_t bucket, int32_t block, bool* is_found) {
  uint32_t low = 0, high = map->count;
  while(low < high) {
    uint32_t middle = low + (high - low) / 2;
    if(compare_key(&map->cells[middle], holder, bucket, block) < 0) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  *is_found = low < map->count &&
              compare_key(&map->cells[low], holder, bucket, block) == 0;
  return low;
}

/* the cell in, replacing one with its key */
static ft_focusmap_result put_cell(ft_focusmap* map,
                                   const ft_focusmap_cell* cell) {
  bool is_found;
  uint32_t at = locate(map, cell->holder, cell->bucket, cell->block, &is_found);
  if(is_found) {
    map->cells[at] = *cell;
    return FT_FOCUSMAP_OK;
  }
  if(map->count == FT_FOCUSMAP_CELLS_MAX) return FT_FOCUSMAP_FULL;
  memmove(&map->cells[at + 1], &map->cells[at],
          (map->count - at) * sizeof map->cells[0]);
  map->cells[at] = *cell;
  map->count++;
  return FT_FOCUSMAP_OK;
}

/* the cell with key's key out; false when there was none */
static bool remove_cell(ft_focusmap* map, const ft_focusmap_cell* key) {
  bool is_found;
  uint32_t at = locate(map, key->holder, key->bucket, key->block, &is_found);
  if(!is_found) return false;
  memmove(&map->cells[at], &map->cells[at + 1],
          (map->count - at - 1) * sizeof map->cells[0]);
  map->count--;
  return true;
}

/* the header line: version into *version; false when it is not one */
static bool read_header(const char* line, size_t length, int64_t* version) {
  size_t magic = sizeof MAGIC - 1;
  word w;
  while(length > 0 && is_space(line[length - 1])) length--;
  if(length <= magic || memcmp(line, MAGIC, magic) != 0) return false;
  w.at = line + magic;
  w.length = length - magic;
  return read_integer(&w, false, 999, version);
}

ft_focusmap_result ft_parse_focusmap(ft_focusmap* map, const char* text,
                                     size_t length, ft_err* error) {
  size_t at = 0, line_length;
  const char* line;
  uint32_t number = 0;
  int64_t version;
  map->count = 0;
  while(next_line(text, length, &at, &line, &line_length)) {
    ft_focusmap_cell cell;
    const char* why = "";
    number++;
    if(number == 1) {
      if(!read_header(line, line_length, &version)) {
        ft_fail(error, "focusmap: the first line is not # focusmap 1");
        return FT_FOCUSMAP_BAD;
      }
      if(version != FT_FOCUSMAP_VERSION) {
        ft_fail(error, "focusmap: version %lld, this reads 1",
                (long long)version);
        return FT_FOCUSMAP_BAD;
      }
      continue;
    }
    switch(parse_line(line, line_length, &cell, &why)) {
      case LINE_BLANK:
        break;
      case LINE_CELL:
        if(put_cell(map, &cell) != FT_FOCUSMAP_OK) {
          map->count = 0;
          ft_fail(error, "focusmap line %u: more than %d cells",
                  (unsigned)number, FT_FOCUSMAP_CELLS_MAX);
          return FT_FOCUSMAP_BAD;
        }
        break;
      case LINE_DELETE:
        map->count = 0;
        ft_fail(error, "focusmap line %u: a delete line in the file",
                (unsigned)number);
        return FT_FOCUSMAP_BAD;
      case LINE_BAD:
        map->count = 0;
        ft_fail(error, "focusmap line %u: %s", (unsigned)number, why);
        return FT_FOCUSMAP_BAD;
    }
  }
  return FT_FOCUSMAP_OK;
}

/* n bytes of s after text's *length bytes, as many as fit (NUL kept);
 * *length counts them all */
static void append(char* text, size_t capacity, size_t* length, const char* s,
                   size_t n) {
  if(capacity > 0 && *length < capacity - 1) {
    size_t room = capacity - 1 - *length;
    size_t kept = n < room ? n : room;
    memcpy(text + *length, s, kept);
    text[*length + kept] = 0;
  }
  *length += n;
}

/* value in decimal into digits (no NUL); its length */
static size_t write_integer(int64_t value, char digits[24]) {
  char reversed[24];
  size_t count = 0, length = 0;
  uint64_t magnitude =
    value < 0 ? (uint64_t)0 - (uint64_t)value : (uint64_t)value;
  do {
    reversed[count++] = (char)('0' + magnitude % 10);
    magnitude /= 10;
  } while(magnitude > 0);
  if(value < 0) digits[length++] = '-';
  while(count > 0) digits[length++] = reversed[--count];
  return length;
}

size_t ft_format_focusmap_cell(const ft_focusmap_cell* cell,
                               char line[FT_FOCUSMAP_LINE_MAX]) {
  const int64_t numbers[5] = {cell->bucket, cell->block, cell->offset,
                              cell->conf, cell->date};
  char digits[24];
  size_t length = 0;
  line[0] = 0;
  append(line, FT_FOCUSMAP_LINE_MAX, &length, cell->holder,
         strlen(cell->holder));
  for(int index = 0; index < 5; index++) {
    append(line, FT_FOCUSMAP_LINE_MAX, &length, " ", 1);
    size_t n = write_integer(numbers[index], digits);
    append(line, FT_FOCUSMAP_LINE_MAX, &length, digits, n);
  }
  if(cell->is_suspect) {
    append(line, FT_FOCUSMAP_LINE_MAX, &length, " suspect", 8);
  }
  append(line, FT_FOCUSMAP_LINE_MAX, &length, "\n", 1);
  return length;
}

size_t ft_format_focusmap(const ft_focusmap* map, char* text, size_t capacity) {
  size_t length = 0;
  if(capacity > 0) text[0] = 0;
  append(text, capacity, &length, HEADER, sizeof HEADER - 1);
  for(uint32_t index = 0; index < map->count; index++) {
    char line[FT_FOCUSMAP_LINE_MAX];
    size_t n = ft_format_focusmap_cell(&map->cells[index], line);
    append(text, capacity, &length, line, n);
  }
  return length;
}

void ft_clear_focusmap(ft_focusmap* map) { map->count = 0; }

/* the valid text's cell lines whose key is neither in the map nor on an
 * earlier line: the cells a merge adds (quadratic: only near full) */
static uint32_t count_new_keys(const ft_focusmap* map, const char* text,
                               size_t length) {
  size_t at = 0, line_length;
  const char* line;
  const char* why = "";
  ft_focusmap_cell cell;
  uint32_t count = 0;
  bool is_found;
  while(next_line(text, length, &at, &line, &line_length)) {
    if(parse_line(line, line_length, &cell, &why) != LINE_CELL) continue;
    locate(map, cell.holder, cell.bucket, cell.block, &is_found);
    size_t before = (size_t)(line - text), earlier_at = 0, earlier_length;
    const char* earlier;
    ft_focusmap_cell other;
    while(!is_found &&
          earlier_at < before &&
          next_line(text, length, &earlier_at, &earlier, &earlier_length)) {
      is_found =
        parse_line(earlier, earlier_length, &other, &why) == LINE_CELL &&
        compare_key(&other, cell.holder, cell.bucket, cell.block) == 0;
    }
    if(!is_found) count++;
  }
  return count;
}

ft_focusmap_result ft_merge_focusmap(ft_focusmap* map, const char* text,
                                     size_t length, uint32_t* changed,
                                     ft_err* error) {
  size_t at = 0, line_length;
  const char* line;
  uint32_t number = 0, inserts = 0;
  ft_focusmap_cell cell;
  const char* why = "";
  bool is_found;
  *changed = 0;
  /* every line checked and the new keys counted first: all or none */
  while(next_line(text, length, &at, &line, &line_length)) {
    number++;
    switch(parse_line(line, line_length, &cell, &why)) {
      case LINE_BLANK:
      case LINE_DELETE:
        break;
      case LINE_CELL:
        locate(map, cell.holder, cell.bucket, cell.block, &is_found);
        if(!is_found) inserts++;
        break;
      case LINE_BAD:
        ft_fail(error, "focusmap line %u: %s", (unsigned)number, why);
        return FT_FOCUSMAP_BAD;
    }
  }
  /* past the room: counted again, a key repeated in the body once */
  if(inserts > FT_FOCUSMAP_CELLS_MAX - map->count &&
     count_new_keys(map, text, length) > FT_FOCUSMAP_CELLS_MAX - map->count) {
    ft_fail(error, "focusmap: more than %d cells", FT_FOCUSMAP_CELLS_MAX);
    return FT_FOCUSMAP_FULL;
  }
  /* then applied: nothing can fail now */
  at = 0;
  while(next_line(text, length, &at, &line, &line_length)) {
    switch(parse_line(line, line_length, &cell, &why)) {
      case LINE_CELL:
        put_cell(map, &cell);
        (*changed)++;
        break;
      case LINE_DELETE:
        if(remove_cell(map, &cell)) (*changed)++;
        break;
      case LINE_BLANK:
      case LINE_BAD:
        break;
    }
  }
  return FT_FOCUSMAP_OK;
}

const ft_focusmap_cell* ft_find_focusmap_cell(const ft_focusmap* map,
                                              const char* holder,
                                              int32_t bucket, int32_t block) {
  bool is_found;
  uint32_t at = locate(map, holder, bucket, block, &is_found);
  return is_found ? &map->cells[at] : NULL;
}

bool ft_has_focusmap_bucket(const ft_focusmap* map, const char* holder,
                            int32_t bucket) {
  bool is_found;
  /* blocks start at 0: the first cell at or after (holder, bucket, 0) */
  uint32_t at = locate(map, holder, bucket, 0, &is_found);
  return at < map->count &&
         strcmp(map->cells[at].holder, holder) == 0 &&
         map->cells[at].bucket == bucket;
}

static bool is_key(const char* holder, int32_t bucket, int32_t block) {
  return ft_is_focusmap_holder(holder) &&
         bucket > 0 &&
         bucket <= FT_FOCUSMAP_BUCKET_MAX &&
         bucket % 50 == 0 &&
         block >= 0 &&
         block <= FT_FOCUSMAP_BLOCK_MAX;
}

ft_focusmap_result ft_record_focusmap_sweep(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            int32_t block, int64_t offset,
                                            uint32_t date,
                                            ft_focusmap_cell* written) {
  ft_focusmap_cell cell;
  if(!is_key(holder, bucket, block) ||
     !is_date(date) ||
     offset < -FT_FOCUSMAP_OFFSET_MAX ||
     offset > FT_FOCUSMAP_OFFSET_MAX) {
    return FT_FOCUSMAP_BAD;
  }
  memset(&cell, 0, sizeof cell);
  memcpy(cell.holder, holder, strlen(holder));
  cell.bucket = bucket;
  cell.block = block;
  cell.offset = offset;
  cell.conf = 1;
  cell.date = date;
  ft_focusmap_result result = put_cell(map, &cell);
  if(result == FT_FOCUSMAP_OK) *written = cell;
  return result;
}

/* the cell with that key, to change; NULL: none (or a bad key) */
static ft_focusmap_cell* find_own(ft_focusmap* map, const char* holder,
                                  int32_t bucket, int32_t block) {
  bool is_found;
  if(!is_key(holder, bucket, block)) return NULL;
  uint32_t at = locate(map, holder, bucket, block, &is_found);
  return is_found ? &map->cells[at] : NULL;
}

ft_focusmap_result ft_record_focusmap_pass(ft_focusmap* map, const char* holder,
                                           int32_t bucket, int32_t block,
                                           uint32_t date,
                                           ft_focusmap_cell* written) {
  ft_focusmap_cell* cell = find_own(map, holder, bucket, block);
  if(cell == NULL || cell->is_suspect || !is_date(date)) return FT_FOCUSMAP_BAD;
  if(cell->conf < FT_FOCUSMAP_CONF_MAX) cell->conf++;
  cell->date = date;
  *written = *cell;
  return FT_FOCUSMAP_OK;
}

ft_focusmap_result ft_mark_focusmap_suspect(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            int32_t block, uint32_t date,
                                            ft_focusmap_cell* written) {
  ft_focusmap_cell* cell = find_own(map, holder, bucket, block);
  if(cell == NULL || !is_date(date)) return FT_FOCUSMAP_BAD;
  cell->conf = 0;
  cell->is_suspect = true;
  cell->date = date;
  *written = *cell;
  return FT_FOCUSMAP_OK;
}

/* a measured cell of holder at bucket */
static bool is_measured_of(const ft_focusmap_cell* cell, const char* holder,
                           int32_t bucket) {
  return !cell->is_suspect &&
         cell->bucket == bucket &&
         strcmp(cell->holder, holder) == 0;
}

static double det3(double a, double b, double c, double d, double e, double f,
                   double g, double h, double i) {
  return a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
}

int32_t ft_fill_focusmap_gap(const ft_focusmap* map, const char* holder,
                             int32_t bucket, int32_t block, int64_t* offset) {
  const ft_focusmap_cell* own =
    ft_find_focusmap_cell(map, holder, bucket, block);
  double s[5] = {0, 0, 0, 0, 0}, t[3] = {0, 0, 0}, mean = 0;
  uint32_t count = 0;
  int32_t low = INT32_MAX, high = -1;
  if(own != NULL && !own->is_suspect) return -1;
  for(uint32_t index = 0; index < map->count; index++) {
    const ft_focusmap_cell* cell = &map->cells[index];
    if(!is_measured_of(cell, holder, bucket)) continue;
    mean += cell->block;
    count++;
    if(cell->block < low) low = cell->block;
    if(cell->block > high) high = cell->block;
  }
  if(count < FT_FOCUSMAP_FIT_BLOCKS_MIN || block <= low || block >= high) {
    return -1;
  }
  /* centred on the mean block: the normal equations stay well
   * conditioned */
  mean /= count;
  for(uint32_t index = 0; index < map->count; index++) {
    const ft_focusmap_cell* cell = &map->cells[index];
    if(!is_measured_of(cell, holder, bucket)) continue;
    double u = cell->block - mean, y = (double)cell->offset, power = 1;
    for(int k = 0; k < 5; k++) {
      s[k] += power;
      if(k < 3) t[k] += power * y;
      power *= u;
    }
  }
  /* y = c0 + c1 u + c2 u^2 by Cramer's rule */
  double d = det3(s[0], s[1], s[2], s[1], s[2], s[3], s[2], s[3], s[4]);
  if(!(fabs(d) > 0)) return -1;
  double c0 = det3(t[0], s[1], s[2], t[1], s[2], s[3], t[2], s[3], s[4]) / d;
  double c1 = det3(s[0], t[0], s[2], s[1], t[1], s[3], s[2], t[2], s[4]) / d;
  double c2 = det3(s[0], s[1], t[0], s[1], s[2], t[1], s[2], s[3], t[2]) / d;
  double u = block - mean;
  *offset = (int64_t)lround(c0 + c1 * u + c2 * u * u);
  return 0;
}

int64_t ft_get_focusmap_spread(const ft_focusmap* map, const char* holder,
                               int32_t bucket, int32_t first_block,
                               int32_t last_block) {
  int64_t low = 0, high = 0;
  bool has_any = false;
  for(uint32_t index = 0; index < map->count; index++) {
    const ft_focusmap_cell* cell = &map->cells[index];
    if(!is_measured_of(cell, holder, bucket) ||
       cell->block < first_block ||
       cell->block > last_block) {
      continue;
    }
    if(!has_any || cell->offset < low) low = cell->offset;
    if(!has_any || cell->offset > high) high = cell->offset;
    has_any = true;
  }
  return high - low;
}

static bool is_counted(const ft_focusmap_cell* cell, int32_t bucket) {
  return !cell->is_suspect && cell->bucket == bucket;
}

/* the k-th smallest (from 0) counted offset at bucket; k < their count */
static int64_t kth_offset(const ft_focusmap* map, int32_t bucket, uint32_t k) {
  for(uint32_t index = 0; index < map->count; index++) {
    if(!is_counted(&map->cells[index], bucket)) continue;
    int64_t value = map->cells[index].offset;
    uint32_t less = 0, equal = 0;
    for(uint32_t other = 0; other < map->count; other++) {
      if(!is_counted(&map->cells[other], bucket)) continue;
      if(map->cells[other].offset < value) less++;
      if(map->cells[other].offset == value) equal++;
    }
    if(less <= k && k < less + equal) return value;
  }
  return 0;
}

uint32_t ft_get_focusmap_median(const ft_focusmap* map, int32_t bucket,
                                int64_t* median) {
  uint32_t count = 0;
  for(uint32_t index = 0; index < map->count; index++) {
    if(is_counted(&map->cells[index], bucket)) count++;
  }
  if(count == 0) return 0;
  int64_t lower = kth_offset(map, bucket, (count - 1) / 2);
  int64_t upper = kth_offset(map, bucket, count / 2);
  *median = (lower + upper) / 2;
  return count;
}

bool ft_needs_focus_calibration(const ft_focusmap* map, int32_t bucket,
                                double dof95, int64_t* median) {
  int64_t value = 0;
  uint32_t count = ft_get_focusmap_median(map, bucket, &value);
  if(median != NULL) *median = value;
  return count >= FT_FOCUSMAP_MEDIAN_CELLS_MIN && fabs((double)value) > dof95;
}

int32_t ft_identify_holder(const ft_image* preview,
                           char id[FT_FOCUSMAP_HOLDER_MAX]) {
  (void)preview;
  id[0] = 0;
  return -1;
}
