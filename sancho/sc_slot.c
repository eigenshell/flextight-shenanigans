/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_slot.h: the image goes page by page into the region, from offset
 * 0 up; the sector under a page is erased when the page is its first.
 * touched_bytes runs ahead of each erase, so a failure erases every
 * sector the write may have changed, the half-erased one too. */
#include "sc_slot.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* what erased flash reads as; the last page's tail is filled with it */
#define ERASED_BYTE 0xFF

static bool is_running(const sc_slot_writer* writer) {
  return writer->slot != NULL;
}

/* A region this writer can handle: all three calls there, whole pages
 * that fit the page buffer, whole sectors of pages, a size of sectors. */
static bool is_usable_region(const sc_flash* slot) {
  if(slot->read == NULL || slot->erase == NULL || slot->program == NULL) {
    return false;
  }
  if(slot->page_bytes == 0 || slot->page_bytes > SC_SLOT_PAGE_MAX) {
    return false;
  }
  if(slot->sector_bytes == 0 || slot->sector_bytes % slot->page_bytes != 0) {
    return false;
  }
  return slot->size % slot->sector_bytes == 0;
}

void sc_slot_abort(sc_slot_writer* writer) {
  if(is_running(writer) == false) return;
  /* touched_bytes is a whole number of sectors, inside the region */
  if(writer->touched_bytes > 0) {
    writer->slot->erase(writer->slot->ctx, 0, writer->touched_bytes);
  }
  writer->slot = NULL;
  writer->is_reading_back = false;
}

/* Ends a failed write (sc_slot_abort) and returns -1. The message is
 * written by the caller first: return fail(writer, ft_fail(...)) reads
 * as one step. */
static int32_t fail(sc_slot_writer* writer, int32_t failed) {
  sc_slot_abort(writer);
  return failed;
}

int32_t sc_slot_start(sc_slot_writer* writer, const sc_flash* slot,
                      const sc_sha256* sha256, uint32_t image_bytes,
                      const uint8_t image_sha256[SC_SHA256_BYTES],
                      ft_err* error) {
  memset(writer, 0, sizeof *writer);
  if(is_usable_region(slot) == false) {
    return ft_fail(error, "the slot's flash geometry is not usable");
  }
  if(image_bytes == 0) return ft_fail(error, "the image is empty");
  if(image_bytes > slot->size) {
    return ft_fail(error,
                   "the image (%lu bytes) is bigger than the slot (%lu bytes)",
                   (unsigned long)image_bytes, (unsigned long)slot->size);
  }
  if(sha256->start(sha256->context) != 0) {
    return ft_fail(error, "SHA-256 did not start");
  }
  writer->sha256 = sha256;
  writer->image_bytes = image_bytes;
  memcpy(writer->image_sha256, image_sha256, SC_SHA256_BYTES);
  /* last: from here on the write is running */
  writer->slot = slot;
  return 0;
}

/* The full page buffer programmed at programmed_bytes, its sector
 * erased first when the page is the sector's first. 0 or -1 (the
 * caller ends the write). */
static int32_t program_page(sc_slot_writer* writer, ft_err* error) {
  const sc_flash* slot = writer->slot;
  uint32_t offset = writer->programmed_bytes;
  if(offset % slot->sector_bytes == 0) {
    /* counted before the erase: a half-done erase is erased again */
    writer->touched_bytes = offset + slot->sector_bytes;
    if(slot->erase(slot->ctx, offset, slot->sector_bytes) != 0) {
      return ft_fail(error, "flash erase failed at %lu", (unsigned long)offset);
    }
  }
  if(slot->program(slot->ctx, offset, writer->page, slot->page_bytes) != 0) {
    return ft_fail(error, "flash program failed at %lu", (unsigned long)offset);
  }
  writer->programmed_bytes = offset + slot->page_bytes;
  writer->page_fill = 0;
  return 0;
}

int32_t sc_slot_add(sc_slot_writer* writer, const uint8_t* data,
                    uint32_t length, ft_err* error) {
  if(is_running(writer) == false || writer->is_reading_back) {
    return ft_fail(error, "no image is being written");
  }
  /* written as a subtraction: received_bytes + length could wrap */
  if(length > writer->image_bytes - writer->received_bytes) {
    return fail(writer, ft_fail(error, "more than the image's %lu bytes came",
                                (unsigned long)writer->image_bytes));
  }
  if(length > 0 &&
     writer->sha256->add(writer->sha256->context, data, length) != 0) {
    return fail(writer, ft_fail(error, "SHA-256 failed"));
  }
  uint32_t page_bytes = writer->slot->page_bytes;
  uint32_t taken = 0;
  while(taken < length) {
    uint32_t room = page_bytes - writer->page_fill;
    uint32_t left = length - taken;
    uint32_t part = left < room ? left : room;
    memcpy(writer->page + writer->page_fill, data + taken, part);
    writer->page_fill += part;
    taken += part;
    if(writer->page_fill == page_bytes && program_page(writer, error) != 0) {
      return fail(writer, -1);
    }
  }
  writer->received_bytes += length;
  return 0;
}

int32_t sc_slot_finish(sc_slot_writer* writer, ft_err* error) {
  uint8_t digest[SC_SHA256_BYTES];
  if(is_running(writer) == false || writer->is_reading_back) {
    return ft_fail(error, "no image is being written");
  }
  if(writer->received_bytes != writer->image_bytes) {
    return fail(writer, ft_fail(error, "the image ended after %lu of %lu bytes",
                                (unsigned long)writer->received_bytes,
                                (unsigned long)writer->image_bytes));
  }
  if(writer->page_fill > 0) {
    uint32_t page_bytes = writer->slot->page_bytes;
    memset(writer->page + writer->page_fill, ERASED_BYTE,
           page_bytes - writer->page_fill);
    writer->page_fill = page_bytes;
    if(program_page(writer, error) != 0) return fail(writer, -1);
  }
  if(writer->sha256->finish(writer->sha256->context, digest) != 0) {
    return fail(writer, ft_fail(error, "SHA-256 failed"));
  }
  if(memcmp(digest, writer->image_sha256, SC_SHA256_BYTES) != 0) {
    return fail(writer,
                ft_fail(error, "the image's SHA-256 is not the manifest's"));
  }
  /* the same digest again, over what the flash now holds */
  if(writer->sha256->start(writer->sha256->context) != 0) {
    return fail(writer, ft_fail(error, "SHA-256 did not start"));
  }
  writer->read_back_bytes = 0;
  writer->is_reading_back = true;
  return 0;
}

sc_slot_progress sc_slot_read_back(sc_slot_writer* writer, uint32_t max_bytes,
                                   ft_err* error) {
  uint8_t digest[SC_SHA256_BYTES];
  if(is_running(writer) == false || writer->is_reading_back == false) {
    ft_fail(error, "no image is being read back");
    return SC_SLOT_FAILED;
  }
  const sc_flash* slot = writer->slot;
  const sc_sha256* sha256 = writer->sha256;
  /* the page buffer, free by now, holds each piece read */
  uint32_t end = writer->image_bytes;
  if(max_bytes < end - writer->read_back_bytes) {
    end = writer->read_back_bytes + max_bytes;
  }
  while(writer->read_back_bytes < end) {
    uint32_t offset = writer->read_back_bytes;
    uint32_t left = end - offset;
    uint32_t part = left < SC_SLOT_PAGE_MAX ? left : SC_SLOT_PAGE_MAX;
    if(slot->read(slot->ctx, offset, writer->page, part) != 0) {
      fail(writer,
           ft_fail(error, "flash read failed at %lu", (unsigned long)offset));
      return SC_SLOT_FAILED;
    }
    if(sha256->add(sha256->context, writer->page, part) != 0) {
      fail(writer, ft_fail(error, "SHA-256 failed"));
      return SC_SLOT_FAILED;
    }
    writer->read_back_bytes = offset + part;
  }
  if(writer->read_back_bytes < writer->image_bytes) return SC_SLOT_MORE;
  if(sha256->finish(sha256->context, digest) != 0) {
    fail(writer, ft_fail(error, "SHA-256 failed"));
    return SC_SLOT_FAILED;
  }
  if(memcmp(digest, writer->image_sha256, SC_SHA256_BYTES) != 0) {
    fail(writer, ft_fail(error, "the slot does not read back as the image"));
    return SC_SLOT_FAILED;
  }
  /* done: the image stays, the write ends */
  writer->slot = NULL;
  writer->is_reading_back = false;
  return SC_SLOT_DONE;
}
