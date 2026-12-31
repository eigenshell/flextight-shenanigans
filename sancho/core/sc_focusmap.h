/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SC_FOCUSMAP_H
#define SC_FOCUSMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ft_focusmap.h"
#include "ft_scanner_mark.h"
#include "sc_thread.h"

#define SC_FOCUSMAP_REASON_MAX 200

#define SC_FOCUSMAP_FLUSH_RECHECK_MS 250

typedef int32_t sc_focusmap_store(void* context, const char* text,
                                  size_t length);

typedef enum sc_focusmap_origin {
  SC_FOCUSMAP_MISSING,
  SC_FOCUSMAP_LOADED,
  SC_FOCUSMAP_CORRUPT_STARTED_EMPTY
} sc_focusmap_origin;

typedef struct sc_focusmap_status {
  sc_focusmap_origin origin;
  uint32_t holder_bucket_records;
  bool is_dirty;
  bool is_store_failed;
} sc_focusmap_status;

typedef struct sc_focusmap {
  ft_focusmap map;
  char scanner_id_or_empty[FT_SCANNER_ID_BYTES + 1];
  sc_focusmap_origin origin;
  bool is_dirty;
  bool is_store_failed;
  bool is_flushing;
  sc_focusmap_store* store;
  void* store_context;
  sc_lock lock;
} sc_focusmap;

void sc_focusmap_init(sc_focusmap* focusmap, sc_focusmap_store* store_or_null,
                      void* store_context);

void sc_focusmap_destroy(sc_focusmap* focusmap);

sc_focusmap_origin sc_focusmap_load(sc_focusmap* focusmap,
                                    const char* stored_text_or_null,
                                    size_t length,
                                    char reason[SC_FOCUSMAP_REASON_MAX]);

void sc_focusmap_copy_scanner_id(
  sc_focusmap* focusmap, char scanner_id_or_empty_out[FT_SCANNER_ID_BYTES + 1]);

void sc_focusmap_claim_for(sc_focusmap* focusmap, const char* scanner_id);

ft_focusmap_result sc_focusmap_merge(sc_focusmap* focusmap, const char* text,
                                     size_t length, uint32_t* changed,
                                     char reason[SC_FOCUSMAP_REASON_MAX]);

typedef struct sc_focusmap_buffer {
  void* (*allocate_or_null)(void* context, size_t bytes);
  void (*release)(void* context, void* bytes);
  void* context;
} sc_focusmap_buffer;

#define SC_FOCUSMAP_FLUSH_OUT_OF_MEMORY (-2)

int32_t sc_focusmap_flush(sc_focusmap* focusmap,
                          const sc_focusmap_buffer* buffer);

int32_t sc_focusmap_empty_and_store(sc_focusmap* focusmap);

size_t sc_focusmap_text(sc_focusmap* focusmap, char* text, size_t capacity);

#define SC_FOCUSMAP_PIECE_MAX FT_FOCUSMAP_PIECE_BYTES
size_t sc_focusmap_text_piece(sc_focusmap* focusmap,
                              uint32_t* next_record_from_zero,
                              char out[SC_FOCUSMAP_PIECE_MAX]);

sc_focusmap_status sc_focusmap_get_status(sc_focusmap* focusmap);

#endif
