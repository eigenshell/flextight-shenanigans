/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_log_index.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define FIRST_ENTRY_CAPACITY 16
#define FIRST_SLOT_COUNT 64
#define FNV_OFFSET 14695981039346656037ull
#define FNV_PRIME 1099511628211ull

enum { ENTRY_TOPIC, ENTRY_FRAME };

typedef struct frame_order {
  uint64_t frame;
  size_t entry_index;
} frame_order;

static bool texts_are_equal(qx_log_text first, qx_log_text second) {
  return first.length == second.length &&
         (first.length == 0 ||
          memcmp(first.bytes, second.bytes, first.length) == 0);
}

static uint64_t hash_entry(int32_t kind, uint64_t frame, qx_log_text text) {
  uint64_t hash = FNV_OFFSET;
  hash = (hash ^ (uint64_t)kind) * FNV_PRIME;
  for(size_t i = 0; i < sizeof frame; i++)
    hash = (hash ^ ((frame >> (8 * i)) & 0xff)) * FNV_PRIME;
  for(size_t i = 0; i < text.length; i++)
    hash = (hash ^ text.bytes[i]) * FNV_PRIME;
  return hash;
}

static int32_t rebuild_slots(qx_log_map* map, size_t slot_count,
                             ft_err* error) {
  size_t* slots;
  if(slot_count > SIZE_MAX / sizeof *slots)
    return ft_fail(error, "out of memory");
  slots = calloc(slot_count, sizeof *slots);
  if(slots == NULL) return ft_fail(error, "out of memory");
  for(size_t i = 0; i < map->count; i++) {
    size_t slot = map->entries[i].hash & (slot_count - 1);
    while(slots[slot] != 0) slot = (slot + 1) & (slot_count - 1);
    slots[slot] = i + 1;
  }
  free(map->slots);
  map->slots = slots;
  map->slot_count = slot_count;
  return 0;
}

static int32_t make_room_for_one_more_entry(qx_log_map* map, ft_err* error) {
  size_t capacity = map->capacity ? map->capacity * 2 : FIRST_ENTRY_CAPACITY;
  qx_log_map_entry* grown;
  if(map->count < map->capacity) return 0;
  if(capacity > SIZE_MAX / sizeof *grown)
    return ft_fail(error, "out of memory");
  grown = realloc(map->entries, capacity * sizeof *grown);
  if(grown == NULL) return ft_fail(error, "out of memory");
  map->entries = grown;
  map->capacity = capacity;
  return 0;
}

static int32_t remember_entry(qx_log_map* map, int32_t kind, uint64_t frame,
                              qx_log_text text, qx_log_id id, ft_err* error) {
  uint64_t hash = hash_entry(kind, frame, text);
  size_t slot;
  if((map->count + 1) * 2 > map->slot_count) {
    size_t slot_count =
      map->slot_count ? map->slot_count * 2 : FIRST_SLOT_COUNT;
    if(rebuild_slots(map, slot_count, error) != 0) return -1;
  }
  slot = hash & (map->slot_count - 1);
  while(map->slots[slot] != 0) {
    qx_log_map_entry* entry = &map->entries[map->slots[slot] - 1];
    if(entry->hash == hash &&
       entry->kind == kind &&
       entry->frame == frame &&
       texts_are_equal(entry->text, text)) {
      entry->id = id;
      return 0;
    }
    slot = (slot + 1) & (map->slot_count - 1);
  }
  if(make_room_for_one_more_entry(map, error) != 0) return -1;
  map->entries[map->count] = (qx_log_map_entry){kind, frame, text, id, hash};
  map->slots[slot] = ++map->count;
  return 0;
}

int32_t qx_log_map_remember_topic(qx_log_map* map, qx_log_text topic,
                                  qx_log_id id, ft_err* error) {
  return remember_entry(map, ENTRY_TOPIC, 0, topic, id, error);
}

int32_t qx_log_map_remember_frame(qx_log_map* map, uint64_t frame,
                                  qx_log_text topic, qx_log_id id,
                                  ft_err* error) {
  return remember_entry(map, ENTRY_FRAME, frame, topic, id, error);
}

void qx_log_map_free(qx_log_map* map) {
  free(map->entries);
  free(map->slots);
  memset(map, 0, sizeof *map);
}

static int32_t append_literal(qx_out* json, const char* literal,
                              ft_err* error) {
  return qx_out_append_bytes(json, literal, strlen(literal), error);
}

static int compare_frame_order(const void* first, const void* second) {
  const frame_order* a = first;
  const frame_order* b = second;
  if(a->frame != b->frame) return a->frame < b->frame ? -1 : 1;
  if(a->entry_index != b->entry_index)
    return a->entry_index < b->entry_index ? -1 : 1;
  return 0;
}

static int32_t check_limit(const qx_out* json, size_t start, size_t limit_bytes,
                           ft_err* error) {
  if(json->length - start > limit_bytes)
    return ft_fail(error, QX_LOG_TOO_MUCH_MESSAGE);
  return 0;
}

static int32_t append_name_and_id(qx_out* json, const qx_log_map_entry* entry,
                                  ft_err* error) {
  if(qx_log_append_text(json, entry->text, error) != 0 ||
     qx_out_append_bytes(json, ":", 1, error) != 0)
    return -1;
  return qx_log_append_id(json, entry->id, error);
}

static int32_t write_latest_ids(const qx_log_map* map, qx_out* json,
                                size_t start, size_t limit_bytes,
                                ft_err* error) {
  bool is_first = true;
  for(size_t i = 0; i < map->count; i++) {
    const qx_log_map_entry* entry = &map->entries[i];
    if(entry->kind != ENTRY_TOPIC) continue;
    if(is_first == false && qx_out_append_bytes(json, ",", 1, error) != 0)
      return -1;
    is_first = false;
    if(append_name_and_id(json, entry, error) != 0 ||
       check_limit(json, start, limit_bytes, error) != 0)
      return -1;
  }
  return 0;
}

static int32_t write_one_frame(const qx_log_map* map, const frame_order* order,
                               size_t first, size_t count, qx_out* json,
                               ft_err* error) {
  if(qx_out_append_format(json, error, "\"%llu\":{",
                          (unsigned long long)order[first].frame) != 0)
    return -1;
  for(size_t next = first;
      next < count && order[next].frame == order[first].frame; next++) {
    if(next > first && qx_out_append_bytes(json, ",", 1, error) != 0) return -1;
    if(append_name_and_id(json, &map->entries[order[next].entry_index],
                          error) != 0)
      return -1;
  }
  return qx_out_append_bytes(json, "}", 1, error);
}

static int32_t write_frames(const qx_log_map* map, qx_out* json, size_t start,
                            size_t limit_bytes, ft_err* error) {
  size_t count = 0;
  size_t at = 0;
  int32_t status = 0;
  frame_order* order;
  for(size_t i = 0; i < map->count; i++)
    count += map->entries[i].kind == ENTRY_FRAME;
  order = malloc((count ? count : 1) * sizeof *order);
  if(order == NULL) return ft_fail(error, "out of memory");
  for(size_t i = 0, next = 0; i < map->count; i++) {
    if(map->entries[i].kind != ENTRY_FRAME) continue;
    order[next++] = (frame_order){map->entries[i].frame, i};
  }
  qsort(order, count, sizeof *order, compare_frame_order);
  while(at < count && status == 0) {
    size_t next = at;
    if(at > 0) status = qx_out_append_bytes(json, ",", 1, error);
    if(status == 0)
      status = write_one_frame(map, order, at, count, json, error);
    if(status == 0) status = check_limit(json, start, limit_bytes, error);
    while(next < count && order[next].frame == order[at].frame) next++;
    at = next;
  }
  free(order);
  return status;
}

const char* qx_log_end_name(qx_log_end end) {
  switch(end) {
    case QX_LOG_END_WHOLE:
      return "whole";
    case QX_LOG_END_CUT_OFF:
      return "cut_off";
    case QX_LOG_END_MALFORMED:
      return "malformed";
  }
  return "malformed";
}

int32_t qx_log_map_write_index(const qx_log_map* map,
                               const qx_log_summary* summary,
                               size_t limit_bytes, qx_out* json,
                               ft_err* error) {
  size_t start = json->length;
  if(qx_out_append_format(json, error,
                          "{\"whole_bytes\":%llu,\"last_block\":%llu,"
                          "\"lines\":%llu,\"topics\":{",
                          (unsigned long long)summary->whole_bytes,
                          (unsigned long long)summary->last_block,
                          (unsigned long long)summary->lines) != 0 ||
     write_latest_ids(map, json, start, limit_bytes, error) != 0 ||
     append_literal(json, "},\"frames\":{", error) != 0 ||
     write_frames(map, json, start, limit_bytes, error) != 0 ||
     append_literal(json, "}", error) != 0)
    return -1;
  return qx_out_append_format(json, error, ",\"end\":\"%s\"}",
                              qx_log_end_name(summary->end));
}
