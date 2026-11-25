/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "ft_focusmap.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft.h"
#include "ft_holder.h"

/* a line's words at most: a peaks line's three and its eight entries,
 * and one more to see too many */
#define WORDS_MAX (3 + FT_FOCUSMAP_PEAKS_MAX + 1)
/* a cell's words at most */
#define CELL_WORDS_MAX 7
/* a date's bounds, YYYYMMDD */
#define DATE_MIN 20000101
#define DATE_MAX 99991231

/* the header the formatter writes */
static const char HEADER[] =
  "# focusmap 3\n"
  "# holder scale peaks offset/date/crops/miss/width/top ...\n"
  "# holder scale offset offset conf date\n"
  "# holder scale edge strips blocks mean_nm m2_nm2\n"
  "# holder scale block offset conf date [suspect]\n";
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
  /* a holder + bucket's offset */
  LINE_OFFSET,
  /* a holder + bucket's edge history */
  LINE_EDGES,
  /* a holder + bucket's focus search results */
  LINE_PEAKS,
  /* "<holder> <scale> offset -", "... edge -" or "... peaks -": that part
   * deleted (a PUT only) */
  LINE_DELETE_OFFSET,
  LINE_DELETE_EDGES,
  LINE_DELETE_PEAKS,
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
    int64_t digit = c - '0';
    /* checked before the multiply: a 19-digit value overflows int64 */
    if(v > (max - digit) / 10) return false;
    v = v * 10 + digit;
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

/* One peaks entry, "offset/date/crops/miss/width/top" (top may be left
 * out: 0), into *peak; false when it is not one. */
static bool parse_peak(const word* entry, ft_focusmap_peak* peak) {
  static const int64_t maxima[6] = {
    FT_FOCUSMAP_OFFSET_MAX, DATE_MAX,
    FT_FOCUSMAP_CROPS_MAX,  FT_FOCUSMAP_MISS_MAX,
    FT_FOCUSMAP_WIDTH_MAX,  FT_FOCUSMAP_TOP_MAX};
  int64_t values[6] = {0, 0, 0, 0, 0, 0};
  size_t start = 0;
  int parts = 0;
  for(;;) {
    /* a seventh part: not an entry */
    if(parts == 6) return false;
    size_t end = start;
    while(end < entry->length && entry->at[end] != '/') end++;
    word piece = {entry->at + start, end - start};
    if(!read_integer(&piece, parts == 0, maxima[parts], &values[parts])) {
      return false;
    }
    parts++;
    if(end == entry->length) break;
    start = end + 1;
  }
  /* five parts (an entry from before the top) or six */
  if(parts < 5 || !is_date(values[1])) return false;
  peak->offset = values[0];
  peak->date = (uint32_t)values[1];
  peak->crops = (uint32_t)values[2];
  peak->miss = (uint32_t)values[3];
  peak->width_milli = (uint32_t)values[4];
  peak->top_millionths = (uint32_t)values[5];
  return true;
}

/* The holder + bucket line's rest (words[2] is "offset", "edge" or
 * "peaks") into *trust; *why for a bad one. */
static line_kind parse_trust(const word* words, uint32_t count,
                             ft_focusmap_trust* trust, const char** why) {
  int64_t values[4];
  bool is_offset = is_word(&words[2], "offset");
  bool is_peaks = is_word(&words[2], "peaks");
  if(count == 4 && is_word(&words[3], "-")) {
    return is_offset  ? LINE_DELETE_OFFSET
           : is_peaks ? LINE_DELETE_PEAKS
                      : LINE_DELETE_EDGES;
  }
  if(is_peaks) {
    if(count > 3 + FT_FOCUSMAP_PEAKS_MAX) {
      *why = "peaks: at most 8 entries";
      return LINE_BAD;
    }
    for(uint32_t index = 3; index < count; index++) {
      if(!parse_peak(&words[index], &trust->peaks[index - 3])) {
        *why = "a peaks entry is offset/date/crops/miss/width/top";
        return LINE_BAD;
      }
    }
    trust->peak_count = count - 3;
    return LINE_PEAKS;
  }
  if(count == 4) {
    *why = "a delete is: holder scale offset|edge|peaks -";
    return LINE_BAD;
  }
  if(is_offset) {
    if(count != 6) {
      *why = "an offset is: holder scale offset offset conf date";
      return LINE_BAD;
    }
    if(!read_integer(&words[3], true, FT_FOCUSMAP_OFFSET_MAX, &values[0])) {
      *why = "offset: a whole number of steps, -999999..999999";
      return LINE_BAD;
    }
    if(!read_integer(&words[4], false, FT_FOCUSMAP_CONF_MAX, &values[1])) {
      *why = "conf: a whole number 0..9999";
      return LINE_BAD;
    }
    if(!read_integer(&words[5], false, DATE_MAX, &values[2]) ||
       !is_date(values[2])) {
      *why = "date: YYYYMMDD";
      return LINE_BAD;
    }
    trust->has_offset = true;
    trust->offset = values[0];
    trust->conf = (uint32_t)values[1];
    trust->date = (uint32_t)values[2];
    return LINE_OFFSET;
  }
  if(count != 7 ||
     !read_integer(&words[3], false, FT_FOCUSMAP_STRIPS_MAX, &values[0]) ||
     !read_integer(&words[4], false, FT_FOCUSMAP_BLOCKS_MAX, &values[1]) ||
     !read_integer(&words[5], false, FT_FOCUSMAP_MEAN_NM_MAX, &values[2]) ||
     !read_integer(&words[6], false, FT_FOCUSMAP_M2_MAX, &values[3])) {
    *why =
      "an edge history is: holder scale edge strips blocks mean_nm "
      "m2_nm2";
    return LINE_BAD;
  }
  trust->edges.strips = (uint32_t)values[0];
  trust->edges.count = (uint32_t)values[1];
  trust->edges.mean_um = (double)values[2] / 1000;
  trust->edges.m2 = (double)values[3] / 1e6;
  return LINE_EDGES;
}

/* One line (no '\n'): a cell, or a delete's key, into *cell; a holder +
 * bucket's offset or edge history, or its delete's key, into *trust;
 * *why for a bad one. */
static line_kind parse_line(const char* line, size_t length,
                            ft_focusmap_cell* cell, ft_focusmap_trust* trust,
                            const char** why) {
  word words[WORDS_MAX];
  uint32_t count = split_words(line, length, words);
  int64_t bucket, block, offset, conf, date;
  if(count == 0 || words[0].at[0] == '#') return LINE_BLANK;
  memset(cell, 0, sizeof *cell);
  memset(trust, 0, sizeof *trust);
  if(count < 4 || count > WORDS_MAX) {
    *why = "a cell is: holder scale block offset conf date [suspect]";
    return LINE_BAD;
  }
  if(!is_holder_word(words[0].at, words[0].length)) {
    *why = "holder: 1..31 of A-Z a-z 0-9 . _ -";
    return LINE_BAD;
  }
  memcpy(cell->holder, words[0].at, words[0].length);
  memcpy(trust->holder, words[0].at, words[0].length);
  if(!read_integer(&words[1], false, FT_FOCUSMAP_BUCKET_MAX, &bucket) ||
     bucket == 0 ||
     bucket % 50 != 0) {
    *why = "scale: a multiple of 50, 50..99950";
    return LINE_BAD;
  }
  cell->bucket = (int32_t)bucket;
  trust->bucket = (int32_t)bucket;
  if(is_word(&words[2], "offset") ||
     is_word(&words[2], "edge") ||
     is_word(&words[2], "peaks")) {
    return parse_trust(words, count, trust, why);
  }
  if(count == 5 || count > CELL_WORDS_MAX) {
    *why = "a cell is: holder scale block offset conf date [suspect]";
    return LINE_BAD;
  }
  if(!read_integer(&words[2], false, FT_FOCUSMAP_BLOCK_MAX, &block)) {
    *why = "block: a whole number 0..999";
    return LINE_BAD;
  }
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

/* where the holder + bucket is (*is_found), or where it would go */
static uint32_t locate_trust(const ft_focusmap* map, const char* holder,
                             int32_t bucket, bool* is_found) {
  uint32_t low = 0, high = map->trust_count;
  while(low < high) {
    uint32_t middle = low + (high - low) / 2;
    const ft_focusmap_trust* t = &map->trusts[middle];
    int order = strcmp(t->holder, holder);
    if(order < 0 || (order == 0 && t->bucket < bucket)) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  *is_found = low < map->trust_count &&
              strcmp(map->trusts[low].holder, holder) == 0 &&
              map->trusts[low].bucket == bucket;
  return low;
}

/* the holder + bucket's record, made (empty) when there is none; NULL:
 * no room */
static ft_focusmap_trust* own_trust(ft_focusmap* map, const char* holder,
                                    int32_t bucket) {
  bool is_found;
  uint32_t at = locate_trust(map, holder, bucket, &is_found);
  if(is_found) return &map->trusts[at];
  if(map->trust_count == FT_FOCUSMAP_TRUSTS_MAX) return NULL;
  memmove(&map->trusts[at + 1], &map->trusts[at],
          (map->trust_count - at) * sizeof map->trusts[0]);
  ft_focusmap_trust* trust = &map->trusts[at];
  memset(trust, 0, sizeof *trust);
  memcpy(trust->holder, holder, strlen(holder));
  trust->bucket = bucket;
  map->trust_count++;
  return trust;
}

static bool has_edges(const ft_focusmap_trust* trust) {
  return trust->edges.strips > 0 || trust->edges.count > 0;
}

/* the k-th smallest of values (from 0; k below count) */
static int64_t kth_smallest(const int64_t* values, uint32_t count, uint32_t k) {
  for(uint32_t i = 0; i < count; i++) {
    uint32_t less = 0, equal = 0;
    for(uint32_t j = 0; j < count; j++) {
      if(values[j] < values[i]) less++;
      if(values[j] == values[i]) equal++;
    }
    if(less <= k && k < less + equal) return values[i];
  }
  return 0;
}

/* the median of count values (an even count: the mean of the middle
 * two, toward zero) */
static int64_t median_of(const int64_t* values, uint32_t count) {
  int64_t lower = kth_smallest(values, count, (count - 1) / 2);
  int64_t upper = kth_smallest(values, count, count / 2);
  /* C's division truncates toward zero */
  return (lower + upper) / 2;
}

/* the offset, conf and date from the peaks (rule 6: their median, their
 * count, the newest date) */
static void settle_offset(ft_focusmap_trust* trust) {
  int64_t offsets[FT_FOCUSMAP_PEAKS_MAX];
  uint32_t newest = 0;
  for(uint32_t index = 0; index < trust->peak_count; index++) {
    offsets[index] = trust->peaks[index].offset;
    if(trust->peaks[index].date > newest) newest = trust->peaks[index].date;
  }
  trust->has_offset = trust->peak_count > 0;
  trust->offset =
    trust->peak_count > 0 ? median_of(offsets, trust->peak_count) : 0;
  trust->conf = trust->peak_count;
  trust->date = newest;
}

/* a parsed offset, edge or peaks line into the map (the other parts
 * kept); FT_FOCUSMAP_FULL: no room */
static ft_focusmap_result put_trust(ft_focusmap* map,
                                    const ft_focusmap_trust* parsed,
                                    line_kind kind) {
  ft_focusmap_trust* trust = own_trust(map, parsed->holder, parsed->bucket);
  if(trust == NULL) return FT_FOCUSMAP_FULL;
  switch(kind) {
    case LINE_OFFSET:
      /* an old offset line: kept as it is until a peak comes */
      trust->peak_count = 0;
      trust->has_offset = true;
      trust->offset = parsed->offset;
      trust->conf = parsed->conf;
      trust->date = parsed->date;
      break;
    case LINE_PEAKS:
      trust->peak_count = parsed->peak_count;
      memcpy(trust->peaks, parsed->peaks,
             parsed->peak_count * sizeof parsed->peaks[0]);
      settle_offset(trust);
      break;
    default:
      trust->edges = parsed->edges;
      break;
  }
  return FT_FOCUSMAP_OK;
}

/* a delete line's part out (the record too once empty); false when there
 * was nothing to delete */
static bool remove_trust_part(ft_focusmap* map, const ft_focusmap_trust* key,
                              line_kind kind) {
  bool is_found;
  uint32_t at = locate_trust(map, key->holder, key->bucket, &is_found);
  if(!is_found) return false;
  ft_focusmap_trust* trust = &map->trusts[at];
  bool is_changed;
  if(kind == LINE_DELETE_OFFSET || kind == LINE_DELETE_PEAKS) {
    /* the offset is the peaks' median: one goes with the other */
    is_changed = trust->has_offset || trust->peak_count > 0;
    trust->has_offset = false;
    trust->offset = 0;
    trust->conf = 0;
    trust->date = 0;
    trust->peak_count = 0;
  } else {
    is_changed = has_edges(trust);
    memset(&trust->edges, 0, sizeof trust->edges);
  }
  if(!trust->has_offset && !has_edges(trust)) {
    memmove(&map->trusts[at], &map->trusts[at + 1],
            (map->trust_count - at - 1) * sizeof map->trusts[0]);
    map->trust_count--;
  }
  return is_changed;
}

/* cells[first..end) (one holder + bucket): the k-th smallest measured
 * offset (from 0; k below their count) */
static int64_t kth_in(const ft_focusmap* map, uint32_t first, uint32_t end,
                      uint32_t k) {
  for(uint32_t i = first; i < end; i++) {
    if(map->cells[i].is_suspect) continue;
    int64_t value = map->cells[i].offset;
    uint32_t less = 0, equal = 0;
    for(uint32_t j = first; j < end; j++) {
      if(map->cells[j].is_suspect) continue;
      if(map->cells[j].offset < value) less++;
      if(map->cells[j].offset == value) equal++;
    }
    if(less <= k && k < less + equal) return value;
  }
  return 0;
}

/* version 1's cells as offsets: each holder + bucket with measured cells
 * and no offset gets their median, conf 1, the latest date. false: no
 * room for the records */
static bool migrate(ft_focusmap* map) {
  uint32_t first = 0;
  while(first < map->count) {
    const ft_focusmap_cell* head = &map->cells[first];
    uint32_t end = first, measured = 0, date = 0;
    while(end < map->count &&
          map->cells[end].bucket == head->bucket &&
          strcmp(map->cells[end].holder, head->holder) == 0) {
      if(!map->cells[end].is_suspect) {
        measured++;
        if(map->cells[end].date > date) date = map->cells[end].date;
      }
      end++;
    }
    bool is_found;
    locate_trust(map, head->holder, head->bucket, &is_found);
    if(measured > 0 && !is_found) {
      ft_focusmap_trust* trust = own_trust(map, head->holder, head->bucket);
      if(trust == NULL) return false;
      int64_t lower = kth_in(map, first, end, (measured - 1) / 2);
      int64_t upper = kth_in(map, first, end, measured / 2);
      /* C's division truncates toward zero */
      trust->has_offset = true;
      trust->offset = (lower + upper) / 2;
      trust->conf = 1;
      trust->date = date;
      map->is_migrated = true;
    }
    first = end;
  }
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
  int64_t version = 0;
  map->count = 0;
  map->trust_count = 0;
  map->is_migrated = false;
  while(next_line(text, length, &at, &line, &line_length)) {
    ft_focusmap_cell cell;
    ft_focusmap_trust trust;
    const char* why = "";
    line_kind kind;
    number++;
    if(number == 1) {
      if(!read_header(line, line_length, &version)) {
        ft_fail(error, "focusmap: the first line is not # focusmap 3");
        return FT_FOCUSMAP_BAD;
      }
      if(version < 1 || version > FT_FOCUSMAP_VERSION) {
        ft_fail(error, "focusmap: version %lld, this reads 1 to 3",
                (long long)version);
        return FT_FOCUSMAP_BAD;
      }
      continue;
    }
    kind = parse_line(line, line_length, &cell, &trust, &why);
    /* version 1 had cells only */
    if(version == 1 &&
       kind != LINE_BLANK &&
       kind != LINE_CELL &&
       kind != LINE_DELETE &&
       kind != LINE_BAD) {
      kind = LINE_BAD;
      why = "version 1 has cells only";
    }
    switch(kind) {
      case LINE_BLANK:
        break;
      case LINE_CELL:
        if(put_cell(map, &cell) != FT_FOCUSMAP_OK) {
          ft_clear_focusmap(map);
          ft_fail(error, "focusmap line %u: more than %d cells",
                  (unsigned)number, FT_FOCUSMAP_CELLS_MAX);
          return FT_FOCUSMAP_BAD;
        }
        break;
      case LINE_OFFSET:
      case LINE_EDGES:
      case LINE_PEAKS:
        if(put_trust(map, &trust, kind) != FT_FOCUSMAP_OK) {
          ft_clear_focusmap(map);
          ft_fail(error, "focusmap line %u: more than %d holder + scale lines",
                  (unsigned)number, FT_FOCUSMAP_TRUSTS_MAX);
          return FT_FOCUSMAP_BAD;
        }
        break;
      case LINE_DELETE:
      case LINE_DELETE_OFFSET:
      case LINE_DELETE_EDGES:
      case LINE_DELETE_PEAKS:
        ft_clear_focusmap(map);
        ft_fail(error, "focusmap line %u: a delete line in the file",
                (unsigned)number);
        return FT_FOCUSMAP_BAD;
      case LINE_BAD:
        ft_clear_focusmap(map);
        ft_fail(error, "focusmap line %u: %s", (unsigned)number, why);
        return FT_FOCUSMAP_BAD;
    }
  }
  if(version == 1 && !migrate(map)) {
    ft_clear_focusmap(map);
    ft_fail(error, "focusmap: more than %d holder + scales to migrate",
            FT_FOCUSMAP_TRUSTS_MAX);
    return FT_FOCUSMAP_BAD;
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

/* holder, bucket and word, then numbers, as one line into line */
static size_t format_trust_line(const ft_focusmap_trust* trust,
                                const char* name, const int64_t* numbers, int n,
                                char line[FT_FOCUSMAP_LINE_MAX]) {
  char digits[24];
  size_t length = 0;
  line[0] = 0;
  append(line, FT_FOCUSMAP_LINE_MAX, &length, trust->holder,
         strlen(trust->holder));
  append(line, FT_FOCUSMAP_LINE_MAX, &length, " ", 1);
  size_t k = write_integer(trust->bucket, digits);
  append(line, FT_FOCUSMAP_LINE_MAX, &length, digits, k);
  append(line, FT_FOCUSMAP_LINE_MAX, &length, " ", 1);
  append(line, FT_FOCUSMAP_LINE_MAX, &length, name, strlen(name));
  for(int index = 0; index < n; index++) {
    append(line, FT_FOCUSMAP_LINE_MAX, &length, " ", 1);
    k = write_integer(numbers[index], digits);
    append(line, FT_FOCUSMAP_LINE_MAX, &length, digits, k);
  }
  append(line, FT_FOCUSMAP_LINE_MAX, &length, "\n", 1);
  return length;
}

size_t ft_format_focusmap_offset(const ft_focusmap_trust* trust,
                                 char line[FT_FOCUSMAP_LINE_MAX]) {
  const int64_t numbers[3] = {trust->offset, trust->conf, trust->date};
  line[0] = 0;
  /* with peaks the offset is theirs: the peaks line says it */
  if(!trust->has_offset || trust->peak_count > 0) return 0;
  return format_trust_line(trust, "offset", numbers, 3, line);
}

size_t ft_format_focusmap_peaks(const ft_focusmap_trust* trust,
                                char line[FT_FOCUSMAP_PEAKS_LINE_MAX]) {
  char digits[24];
  size_t length = 0, k;
  line[0] = 0;
  if(trust->peak_count == 0) return 0;
  append(line, FT_FOCUSMAP_PEAKS_LINE_MAX, &length, trust->holder,
         strlen(trust->holder));
  append(line, FT_FOCUSMAP_PEAKS_LINE_MAX, &length, " ", 1);
  k = write_integer(trust->bucket, digits);
  append(line, FT_FOCUSMAP_PEAKS_LINE_MAX, &length, digits, k);
  append(line, FT_FOCUSMAP_PEAKS_LINE_MAX, &length, " peaks", 6);
  for(uint32_t index = 0; index < trust->peak_count; index++) {
    const ft_focusmap_peak* peak = &trust->peaks[index];
    const int64_t numbers[6] = {peak->offset,      peak->date,
                                peak->crops,       peak->miss,
                                peak->width_milli, peak->top_millionths};
    for(int part = 0; part < 6; part++) {
      append(line, FT_FOCUSMAP_PEAKS_LINE_MAX, &length, part ? "/" : " ", 1);
      k = write_integer(numbers[part], digits);
      append(line, FT_FOCUSMAP_PEAKS_LINE_MAX, &length, digits, k);
    }
  }
  append(line, FT_FOCUSMAP_PEAKS_LINE_MAX, &length, "\n", 1);
  return length;
}

/* x rounded to a whole number in 0..max */
static int64_t bounded(double x, int64_t max) {
  if(!(x > 0)) return 0;
  if(x >= (double)max) return max;
  return (int64_t)(x + 0.5);
}

size_t ft_format_focusmap_edges(const ft_focusmap_trust* trust,
                                char line[FT_FOCUSMAP_LINE_MAX]) {
  const ft_edgeband* e = &trust->edges;
  const int64_t numbers[4] = {
    e->strips, e->count, bounded(e->mean_um * 1000, FT_FOCUSMAP_MEAN_NM_MAX),
    bounded(e->m2 * 1e6, FT_FOCUSMAP_M2_MAX)};
  line[0] = 0;
  if(!has_edges(trust)) return 0;
  return format_trust_line(trust, "edge", numbers, 4, line);
}

size_t ft_format_focusmap(const ft_focusmap* map, char* text, size_t capacity) {
  char line[FT_FOCUSMAP_PEAKS_LINE_MAX];
  size_t length = 0, n;
  if(capacity > 0) text[0] = 0;
  append(text, capacity, &length, HEADER, sizeof HEADER - 1);
  for(uint32_t index = 0; index < map->trust_count; index++) {
    n = ft_format_focusmap_peaks(&map->trusts[index], line);
    append(text, capacity, &length, line, n);
    n = ft_format_focusmap_offset(&map->trusts[index], line);
    append(text, capacity, &length, line, n);
    n = ft_format_focusmap_edges(&map->trusts[index], line);
    append(text, capacity, &length, line, n);
  }
  for(uint32_t index = 0; index < map->count; index++) {
    n = ft_format_focusmap_cell(&map->cells[index], line);
    append(text, capacity, &length, line, n);
  }
  return length;
}

void ft_clear_focusmap(ft_focusmap* map) {
  map->count = 0;
  map->trust_count = 0;
  map->is_migrated = false;
}

static bool is_trust_kind(line_kind kind) {
  return kind == LINE_OFFSET || kind == LINE_EDGES || kind == LINE_PEAKS;
}

/* the line is a record whose key is new: not in the map */
static bool is_new_key(const ft_focusmap* map, line_kind kind,
                       const ft_focusmap_cell* cell,
                       const ft_focusmap_trust* trust) {
  bool is_found = true;
  if(kind == LINE_CELL) {
    locate(map, cell->holder, cell->bucket, cell->block, &is_found);
  } else if(is_trust_kind(kind)) {
    locate_trust(map, trust->holder, trust->bucket, &is_found);
  }
  return !is_found;
}

/* the valid text's record lines of one sort (cells, or holder +
 * buckets: is_trust) whose key is neither in the map nor on an earlier
 * line: the records a merge adds (quadratic: only near full) */
static uint32_t count_new_keys(const ft_focusmap* map, const char* text,
                               size_t length, bool is_trust) {
  size_t at = 0, line_length;
  const char* line;
  const char* why = "";
  ft_focusmap_cell cell, other_cell;
  ft_focusmap_trust trust, other_trust;
  uint32_t count = 0;
  while(next_line(text, length, &at, &line, &line_length)) {
    line_kind kind = parse_line(line, line_length, &cell, &trust, &why);
    if(is_trust ? !is_trust_kind(kind) : kind != LINE_CELL) continue;
    bool is_found = !is_new_key(map, kind, &cell, &trust);
    size_t before = (size_t)(line - text), earlier_at = 0, earlier_length;
    const char* earlier;
    while(!is_found &&
          earlier_at < before &&
          next_line(text, length, &earlier_at, &earlier, &earlier_length)) {
      line_kind other =
        parse_line(earlier, earlier_length, &other_cell, &other_trust, &why);
      if(is_trust) {
        is_found = is_trust_kind(other) &&
                   other_trust.bucket == trust.bucket &&
                   strcmp(other_trust.holder, trust.holder) == 0;
      } else {
        is_found =
          other == LINE_CELL &&
          compare_key(&other_cell, cell.holder, cell.bucket, cell.block) == 0;
      }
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
  uint32_t number = 0, inserts = 0, trust_inserts = 0;
  ft_focusmap_cell cell;
  ft_focusmap_trust trust;
  const char* why = "";
  *changed = 0;
  /* every line checked and the new keys counted first: all or none */
  while(next_line(text, length, &at, &line, &line_length)) {
    line_kind kind = parse_line(line, line_length, &cell, &trust, &why);
    number++;
    if(kind == LINE_BAD) {
      ft_fail(error, "focusmap line %u: %s", (unsigned)number, why);
      return FT_FOCUSMAP_BAD;
    }
    if(!is_new_key(map, kind, &cell, &trust)) continue;
    if(kind == LINE_CELL) {
      inserts++;
    } else {
      trust_inserts++;
    }
  }
  /* past the room: counted again, a key repeated in the body once */
  if((inserts > FT_FOCUSMAP_CELLS_MAX - map->count &&
      count_new_keys(map, text, length, false) >
        FT_FOCUSMAP_CELLS_MAX - map->count) ||
     (trust_inserts > FT_FOCUSMAP_TRUSTS_MAX - map->trust_count &&
      count_new_keys(map, text, length, true) >
        FT_FOCUSMAP_TRUSTS_MAX - map->trust_count)) {
    ft_fail(error, "focusmap: more than %d cells or %d holder + scales",
            FT_FOCUSMAP_CELLS_MAX, FT_FOCUSMAP_TRUSTS_MAX);
    return FT_FOCUSMAP_FULL;
  }
  /* then applied: nothing can fail now */
  at = 0;
  while(next_line(text, length, &at, &line, &line_length)) {
    line_kind kind = parse_line(line, line_length, &cell, &trust, &why);
    switch(kind) {
      case LINE_CELL:
        put_cell(map, &cell);
        (*changed)++;
        break;
      case LINE_DELETE:
        if(remove_cell(map, &cell)) (*changed)++;
        break;
      case LINE_OFFSET:
      case LINE_EDGES:
      case LINE_PEAKS:
        put_trust(map, &trust, kind);
        (*changed)++;
        break;
      case LINE_DELETE_OFFSET:
      case LINE_DELETE_EDGES:
      case LINE_DELETE_PEAKS:
        if(remove_trust_part(map, &trust, kind)) (*changed)++;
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

/* a key a record may be written under: a holder type ft_holder knows (a
 * map read may hold others: an old holder id, kept and never written) */
static bool is_key(const char* holder, int32_t bucket, int32_t block) {
  return ft_is_focusmap_holder(holder) &&
         ft_find_holder(holder) != NULL &&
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

uint32_t ft_get_focusmap_block_median(const ft_focusmap* map,
                                      const char* holder, int32_t bucket,
                                      int32_t first_block, int32_t last_block,
                                      int64_t* median) {
  int64_t offsets[FT_FOCUSMAP_MEDIAN_BLOCKS_MAX];
  uint32_t count = 0;
  for(int32_t block = first_block;
      block <= last_block && count < FT_FOCUSMAP_MEDIAN_BLOCKS_MAX; block++) {
    const ft_focusmap_cell* cell =
      ft_find_focusmap_cell(map, holder, bucket, block);
    if(cell == NULL || cell->is_suspect) continue;
    /* insertion: offsets stay sorted */
    uint32_t at = count;
    while(at > 0 && offsets[at - 1] > cell->offset) {
      offsets[at] = offsets[at - 1];
      at--;
    }
    offsets[at] = cell->offset;
    count++;
  }
  if(count == 0) return 0;
  /* C's division truncates toward zero, as ft_get_focusmap_median's */
  *median = (offsets[(count - 1) / 2] + offsets[count / 2]) / 2;
  return count;
}

bool ft_needs_focus_calibration(const ft_focusmap* map, int32_t bucket,
                                double dof95, int64_t* median) {
  int64_t value = 0;
  uint32_t count = ft_get_focusmap_median(map, bucket, &value);
  if(median != NULL) *median = value;
  return count >= FT_FOCUSMAP_MEDIAN_CELLS_MIN && fabs((double)value) > dof95;
}

const ft_focusmap_trust* ft_find_focusmap_trust(const ft_focusmap* map,
                                                const char* holder,
                                                int32_t bucket) {
  bool is_found;
  if(holder == NULL) return NULL;
  uint32_t at = locate_trust(map, holder, bucket, &is_found);
  return is_found ? &map->trusts[at] : NULL;
}

/* holder's measured bucket nearest bucket (|scale difference|; a tie:
 * the lower, the first met in key order); NULL: holder never measured */
static const ft_focusmap_trust* find_nearest(const ft_focusmap* map,
                                             const char* holder,
                                             int32_t bucket) {
  const ft_focusmap_trust* nearest = NULL;
  int64_t best = 0;
  if(holder == NULL) return NULL;
  for(uint32_t at = 0; at < map->trust_count; at++) {
    const ft_focusmap_trust* t = &map->trusts[at];
    if(!t->has_offset || strcmp(t->holder, holder) != 0) continue;
    int64_t distance = (int64_t)t->bucket - bucket;
    if(distance < 0) distance = -distance;
    if(nearest == NULL || distance < best) {
      nearest = t;
      best = distance;
    }
  }
  return nearest;
}

uint32_t ft_plan_focusmap(const ft_focusmap* map, const char* holder,
                          int32_t bucket, bool is_peek, int64_t* centre) {
  const ft_focusmap_trust* trust = find_nearest(map, holder, bucket);
  *centre = 0;
  if(trust == NULL) return is_peek ? FT_FOCUSMAP_SWEEP_CROPS : 0;
  *centre = trust->offset;
  return is_peek ? FT_FOCUSMAP_CHECK_CROPS : 0;
}

static bool is_offset(int64_t offset) {
  return offset >= -FT_FOCUSMAP_OFFSET_MAX && offset <= FT_FOCUSMAP_OFFSET_MAX;
}

ft_focusmap_result ft_record_focusmap_offset(ft_focusmap* map,
                                             const char* holder, int32_t bucket,
                                             int64_t offset, uint32_t date,
                                             ft_focusmap_trust* written) {
  if(!is_key(holder, bucket, 0) || !is_date(date) || !is_offset(offset)) {
    return FT_FOCUSMAP_BAD;
  }
  ft_focusmap_trust* trust = own_trust(map, holder, bucket);
  if(trust == NULL) return FT_FOCUSMAP_FULL;
  trust->has_offset = true;
  trust->offset = offset;
  trust->conf = 1;
  trust->date = date;
  *written = *trust;
  return FT_FOCUSMAP_OK;
}

ft_focusmap_result ft_record_focusmap_check(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            int64_t offset, uint32_t date,
                                            ft_focusmap_trust* written) {
  bool is_found;
  if(!is_key(holder, bucket, 0) || !is_date(date) || !is_offset(offset)) {
    return FT_FOCUSMAP_BAD;
  }
  uint32_t at = locate_trust(map, holder, bucket, &is_found);
  if(!is_found || !map->trusts[at].has_offset) return FT_FOCUSMAP_BAD;
  ft_focusmap_trust* trust = &map->trusts[at];
  trust->offset = offset;
  if(trust->conf < FT_FOCUSMAP_CONF_MAX) trust->conf++;
  trust->date = date;
  *written = *trust;
  return FT_FOCUSMAP_OK;
}

ft_focusmap_result ft_record_focusmap_edges(ft_focusmap* map,
                                            const char* holder, int32_t bucket,
                                            const ft_edgeband* edges,
                                            ft_focusmap_trust* written) {
  if(!is_key(holder, bucket, 0) ||
     !isfinite(edges->mean_um) ||
     !isfinite(edges->m2) ||
     edges->strips > FT_FOCUSMAP_STRIPS_MAX ||
     edges->count > FT_FOCUSMAP_BLOCKS_MAX) {
    return FT_FOCUSMAP_BAD;
  }
  ft_focusmap_trust* trust = own_trust(map, holder, bucket);
  if(trust == NULL) return FT_FOCUSMAP_FULL;
  trust->edges = *edges;
  *written = *trust;
  return FT_FOCUSMAP_OK;
}

int32_t ft_identify_holder(const ft_image* preview,
                           char id[FT_FOCUSMAP_HOLDER_MAX]) {
  (void)preview;
  id[0] = 0;
  return -1;
}

ft_focusmap_result ft_record_focusmap_peak(ft_focusmap* map, const char* holder,
                                           int32_t bucket,
                                           const ft_focusmap_peak* peak,
                                           ft_focusmap_trust* written) {
  if(!is_key(holder, bucket, 0) ||
     !is_date(peak->date) ||
     !is_offset(peak->offset) ||
     peak->crops > FT_FOCUSMAP_CROPS_MAX ||
     peak->miss > FT_FOCUSMAP_MISS_MAX ||
     peak->width_milli > FT_FOCUSMAP_WIDTH_MAX ||
     peak->top_millionths > FT_FOCUSMAP_TOP_MAX) {
    return FT_FOCUSMAP_BAD;
  }
  ft_focusmap_trust* trust = own_trust(map, holder, bucket);
  if(trust == NULL) return FT_FOCUSMAP_FULL;
  if(trust->peak_count == 0 && trust->has_offset) {
    /* an old offset line's offset: the oldest peak, no crops */
    ft_focusmap_peak old = {trust->offset, trust->date, 0, 0, 0, 0};
    trust->peaks[0] = old;
    trust->peak_count = 1;
  }
  if(trust->peak_count == FT_FOCUSMAP_PEAKS_MAX) {
    /* full: the oldest goes */
    memmove(&trust->peaks[0], &trust->peaks[1],
            (FT_FOCUSMAP_PEAKS_MAX - 1) * sizeof trust->peaks[0]);
    trust->peak_count--;
  }
  trust->peaks[trust->peak_count++] = *peak;
  settle_offset(trust);
  *written = *trust;
  return FT_FOCUSMAP_OK;
}

ft_focusmap_base_source ft_get_focusmap_base(const ft_focusmap* map,
                                             const char* holder, int32_t bucket,
                                             int64_t* base) {
  const ft_focusmap_trust *below = NULL, *above = NULL;
  *base = 0;
  for(uint32_t at = 0; at < map->trust_count; at++) {
    const ft_focusmap_trust* t = &map->trusts[at];
    if(!t->has_offset || strcmp(t->holder, holder) != 0) continue;
    if(t->bucket == bucket) {
      *base = t->offset;
      return FT_FOCUSMAP_BASE_OWN;
    }
    /* the trusts are in key order: by bucket within a holder */
    if(t->bucket < bucket) below = t;
    if(t->bucket > bucket && above == NULL) above = t;
  }
  if(below != NULL && above != NULL) {
    double share = (double)(bucket - below->bucket) /
                   (double)(above->bucket - below->bucket);
    double value =
      (double)below->offset + share * (double)(above->offset - below->offset);
    *base = (int64_t)(value < 0 ? value - 0.5 : value + 0.5);
    return FT_FOCUSMAP_BASE_BETWEEN;
  }
  if(below != NULL || above != NULL) {
    *base = below != NULL ? below->offset : above->offset;
    return FT_FOCUSMAP_BASE_NEAREST;
  }
  return FT_FOCUSMAP_BASE_CURVE;
}

double ft_get_focusmap_width(const ft_focusmap* map, const char* holder,
                             int32_t bucket) {
  const ft_focusmap_trust* trust = ft_find_focusmap_trust(map, holder, bucket);
  int64_t widths[FT_FOCUSMAP_PEAKS_MAX];
  uint32_t count = 0;
  if(trust == NULL) return 0;
  for(uint32_t index = 0; index < trust->peak_count; index++) {
    if(trust->peaks[index].width_milli > 0) {
      widths[count++] = trust->peaks[index].width_milli;
    }
  }
  return count > 0 ? (double)median_of(widths, count) / 1000 : 0;
}

/* the median of a record's peaks' scores (millionths); 0 when none has
 * one */
static int64_t median_top(const ft_focusmap_trust* trust) {
  int64_t tops[FT_FOCUSMAP_PEAKS_MAX];
  uint32_t count = 0;
  for(uint32_t index = 0; index < trust->peak_count; index++) {
    if(trust->peaks[index].top_millionths > 0) {
      tops[count++] = trust->peaks[index].top_millionths;
    }
  }
  return count > 0 ? median_of(tops, count) : 0;
}

double ft_get_focusmap_typical(const ft_focusmap* map, const char* holder,
                               int32_t bucket) {
  /* its own bucket's, else the holder's nearest bucket with scores */
  int64_t best = 0, best_distance = 0;
  for(uint32_t at = 0; at < map->trust_count; at++) {
    const ft_focusmap_trust* t = &map->trusts[at];
    if(strcmp(t->holder, holder) != 0) continue;
    int64_t top = median_top(t);
    if(top == 0) continue;
    int64_t distance = (int64_t)t->bucket - bucket;
    if(distance < 0) distance = -distance;
    if(best == 0 || distance < best_distance) {
      best = top;
      best_distance = distance;
    }
  }
  return (double)best / 1e6;
}

bool ft_can_skip_focus_crops(const ft_focusmap* map, const char* holder,
                             double dof95_steps) {
  /* the holder's searched results (crops > 0): their dates and misses */
  uint32_t dates[FT_FOCUSMAP_TRUSTS_MAX * FT_FOCUSMAP_PEAKS_MAX];
  int64_t misses[FT_FOCUSMAP_TRUSTS_MAX * FT_FOCUSMAP_PEAKS_MAX];
  uint32_t count = 0;
  for(uint32_t at = 0; at < map->trust_count; at++) {
    const ft_focusmap_trust* t = &map->trusts[at];
    if(strcmp(t->holder, holder) != 0) continue;
    for(uint32_t index = 0; index < t->peak_count; index++) {
      if(t->peaks[index].crops == 0) continue;
      dates[count] = t->peaks[index].date;
      misses[count] = t->peaks[index].miss;
      count++;
    }
  }
  /* the newest FT_FOCUSMAP_SKIP_RECENT: drop the oldest until that many
   * are left */
  while(count > FT_FOCUSMAP_SKIP_RECENT) {
    uint32_t oldest = 0;
    for(uint32_t index = 1; index < count; index++) {
      if(dates[index] < dates[oldest]) oldest = index;
    }
    dates[oldest] = dates[count - 1];
    misses[oldest] = misses[count - 1];
    count--;
  }
  if(count < FT_FOCUSMAP_SKIP_MIN) return false;
  /* the 90th percentile: the smallest miss with >= 90 % at or under it */
  uint32_t k = (count * 9 + 9) / 10 - 1;
  return (double)kth_smallest(misses, count, k) <= dof95_steps / 4;
}
