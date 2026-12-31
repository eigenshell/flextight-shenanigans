/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_focusmap.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ft.h"
#include "ft_focusmap.h"
#include "ft_scanner_mark.h"
#include "sc_thread.h"

typedef char reason_holds_an_ft_err_whole_message
  [sizeof(((ft_err*)0)->message) == SC_FOCUSMAP_REASON_MAX ? 1 : -1];

void sc_focusmap_init(sc_focusmap* focusmap, sc_focusmap_store* store,
                      void* store_context) {
  ft_clear_focusmap(&focusmap->map);
  focusmap->scanner_id_or_empty[0] = 0;
  focusmap->origin = SC_FOCUSMAP_MISSING;
  focusmap->is_dirty = false;
  focusmap->is_store_failed = false;
  focusmap->is_flushing = false;
  focusmap->store = store;
  focusmap->store_context = store_context;
  sc_lock_init(&focusmap->lock, "focus map", SC_LOCK_HELD_ALONE);
}

void sc_focusmap_destroy(sc_focusmap* focusmap) {
  sc_lock_destroy(&focusmap->lock);
}

sc_focusmap_origin sc_focusmap_load(sc_focusmap* focusmap, const char* text,
                                    size_t length,
                                    char reason[SC_FOCUSMAP_REASON_MAX]) {
  ft_err error;
  sc_lock_take(&focusmap->lock);
  focusmap->is_dirty = false;
  reason[0] = 0;
  if(text == NULL) {
    ft_clear_focusmap(&focusmap->map);
    focusmap->origin = SC_FOCUSMAP_MISSING;
  } else if(length > FT_FOCUSMAP_TEXT_BYTES) {
    ft_clear_focusmap(&focusmap->map);
    ft_fail(&error, "focusmap: longer than %d bytes", FT_FOCUSMAP_TEXT_BYTES);
    memcpy(reason, error.message, SC_FOCUSMAP_REASON_MAX);
    focusmap->origin = SC_FOCUSMAP_CORRUPT_STARTED_EMPTY;
  } else if(ft_parse_focusmap(&focusmap->map, text, length, &error) !=
            FT_FOCUSMAP_OK) {
    memcpy(reason, error.message, SC_FOCUSMAP_REASON_MAX);
    focusmap->origin = SC_FOCUSMAP_CORRUPT_STARTED_EMPTY;
  } else {
    focusmap->origin = SC_FOCUSMAP_LOADED;
  }
  sc_focusmap_origin origin = focusmap->origin;
  focusmap->scanner_id_or_empty[0] = 0;
  if(origin == SC_FOCUSMAP_LOADED) {
    ft_find_scanner_mark(text, length, focusmap->scanner_id_or_empty);
  }
  sc_lock_give(&focusmap->lock);
  return origin;
}

void sc_focusmap_copy_scanner_id(
  sc_focusmap* focusmap,
  char scanner_id_or_empty_out[FT_SCANNER_ID_BYTES + 1]) {
  sc_lock_take(&focusmap->lock);
  memcpy(scanner_id_or_empty_out, focusmap->scanner_id_or_empty,
         sizeof focusmap->scanner_id_or_empty);
  sc_lock_give(&focusmap->lock);
}

void sc_focusmap_claim_for(sc_focusmap* focusmap, const char* scanner_id) {
  sc_lock_take(&focusmap->lock);
  if(focusmap->scanner_id_or_empty[0] == 0) {
    memcpy(focusmap->scanner_id_or_empty, scanner_id,
           sizeof focusmap->scanner_id_or_empty);
    if(focusmap->map.trust_count > 0) focusmap->is_dirty = true;
  }
  sc_lock_give(&focusmap->lock);
}

ft_focusmap_result sc_focusmap_merge(sc_focusmap* focusmap, const char* text,
                                     size_t length, uint32_t* changed,
                                     char reason[SC_FOCUSMAP_REASON_MAX]) {
  ft_err error;
  sc_lock_take(&focusmap->lock);
  ft_focusmap_result result =
    ft_merge_focusmap(&focusmap->map, text, length, changed, &error);
  reason[0] = 0;
  if(result != FT_FOCUSMAP_OK) {
    memcpy(reason, error.message, SC_FOCUSMAP_REASON_MAX);
  }
  if(result == FT_FOCUSMAP_OK && *changed > 0) focusmap->is_dirty = true;
  sc_lock_give(&focusmap->lock);
  return result;
}

static size_t measure_the_text(const ft_focusmap* map) {
  char piece[FT_FOCUSMAP_PIECE_BYTES];
  size_t length = 0;
  for(uint32_t index = 0; index <= map->trust_count; index++) {
    length += ft_format_focusmap_piece(map, index, piece);
  }
  return length;
}

static char* format_the_text_or_null(const sc_focusmap* focusmap,
                                     const sc_focusmap_buffer* buffer,
                                     size_t* length) {
  const ft_focusmap* map = &focusmap->map;
  bool is_owned = focusmap->scanner_id_or_empty[0] != 0;
  size_t capacity =
    measure_the_text(map) + 1 + (is_owned ? FT_SCANNER_MARK_BYTES : 0);
  char* text = buffer->allocate_or_null(buffer->context, capacity);
  if(text == NULL) return NULL;
  *length = ft_format_focusmap(map, text, capacity);
  *length =
    ft_replace_scanner_mark(text, *length, focusmap->scanner_id_or_empty);
  return text;
}

static void wait_while_flushing(sc_focusmap* focusmap) {
  while(focusmap->is_flushing) {
    sc_lock_wait(&focusmap->lock, SC_FOCUSMAP_FLUSH_RECHECK_MS);
  }
}

static size_t format_the_header_alone(const ft_focusmap* map,
                                      char out[FT_FOCUSMAP_PIECE_BYTES]) {
  return ft_format_focusmap_piece(map, 0, out);
}

static int32_t store_outside_the_lock_then_give_it(sc_focusmap* focusmap,
                                                   const char* text,
                                                   size_t length) {
  focusmap->is_dirty = false;
  focusmap->is_flushing = true;
  sc_focusmap_store* store = focusmap->store;
  void* context = focusmap->store_context;
  sc_lock_give(&focusmap->lock);
  int32_t result = store(context, text, length);
  sc_lock_take(&focusmap->lock);
  focusmap->is_flushing = false;
  focusmap->is_store_failed = result != 0;
  if(result != 0) focusmap->is_dirty = true;
  sc_lock_wake(&focusmap->lock);
  sc_lock_give(&focusmap->lock);
  return result == 0 ? 0 : -1;
}

int32_t sc_focusmap_flush(sc_focusmap* focusmap,
                          const sc_focusmap_buffer* buffer) {
  sc_lock_take(&focusmap->lock);
  wait_while_flushing(focusmap);
  if(focusmap->is_dirty && focusmap->store == NULL) focusmap->is_dirty = false;
  if(focusmap->is_dirty == false) {
    sc_lock_give(&focusmap->lock);
    return 0;
  }
  size_t length = 0;
  char* text = format_the_text_or_null(focusmap, buffer, &length);
  if(text == NULL) {
    focusmap->is_store_failed = true;
    sc_lock_give(&focusmap->lock);
    return SC_FOCUSMAP_FLUSH_OUT_OF_MEMORY;
  }
  int32_t result = store_outside_the_lock_then_give_it(focusmap, text, length);
  buffer->release(buffer->context, text);
  return result;
}

int32_t sc_focusmap_empty_and_store(sc_focusmap* focusmap) {
  char empty_text[FT_FOCUSMAP_PIECE_BYTES];
  sc_lock_take(&focusmap->lock);
  wait_while_flushing(focusmap);
  ft_clear_focusmap(&focusmap->map);
  focusmap->scanner_id_or_empty[0] = 0;
  if(focusmap->store == NULL) {
    focusmap->is_dirty = false;
    sc_lock_give(&focusmap->lock);
    return 0;
  }
  size_t length = format_the_header_alone(&focusmap->map, empty_text);
  return store_outside_the_lock_then_give_it(focusmap, empty_text, length);
}

size_t sc_focusmap_text(sc_focusmap* focusmap, char* text, size_t capacity) {
  sc_lock_take(&focusmap->lock);
  size_t length = ft_format_focusmap(&focusmap->map, text, capacity);
  sc_lock_give(&focusmap->lock);
  return length;
}

size_t sc_focusmap_text_piece(sc_focusmap* focusmap, uint32_t* next,
                              char out[SC_FOCUSMAP_PIECE_MAX]) {
  size_t length = 0;
  out[0] = 0;
  sc_lock_take(&focusmap->lock);
  while(length == 0 && *next <= focusmap->map.trust_count) {
    length = ft_format_focusmap_piece(&focusmap->map, *next, out);
    (*next)++;
  }
  sc_lock_give(&focusmap->lock);
  return length;
}

sc_focusmap_status sc_focusmap_get_status(sc_focusmap* focusmap) {
  sc_focusmap_status status;
  sc_lock_take(&focusmap->lock);
  status.origin = focusmap->origin;
  status.holder_bucket_records = focusmap->map.trust_count;
  status.is_dirty = focusmap->is_dirty;
  status.is_store_failed = focusmap->is_store_failed;
  sc_lock_give(&focusmap->lock);
  return status;
}
