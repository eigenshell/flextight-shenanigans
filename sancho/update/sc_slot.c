/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_slot.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define ERASED_BYTE 0xFF

static bool is_running(const sc_slot_writer* writer) {
  return writer->slot != NULL;
}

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
  return slot->sector_multiple_region_bytes % slot->sector_bytes == 0;
}

void sc_slot_abort(sc_slot_writer* writer) {
  if(is_running(writer) == false) return;
  if(writer->touched_bytes > 0) {
    writer->slot->erase(writer->slot->ctx, 0, writer->touched_bytes);
  }
  writer->slot = NULL;
  writer->is_reading_back = false;
}

static int32_t end_failed_write(sc_slot_writer* writer, int32_t failed) {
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
  if(image_bytes > slot->sector_multiple_region_bytes) {
    return ft_fail(error,
                   "the image (%lu bytes) is bigger than the slot (%lu bytes)",
                   (unsigned long)image_bytes,
                   (unsigned long)slot->sector_multiple_region_bytes);
  }
  if(sha256->start(sha256->context) != 0) {
    return ft_fail(error, "SHA-256 did not start");
  }
  writer->sha256 = sha256;
  writer->image_bytes = image_bytes;
  memcpy(writer->image_sha256, image_sha256, SC_SHA256_BYTES);
  writer->slot = slot;
  return 0;
}

static int32_t program_page(sc_slot_writer* writer, ft_err* error) {
  const sc_flash* slot = writer->slot;
  uint32_t offset = writer->programmed_bytes;
  if(offset % slot->sector_bytes == 0) {
    writer->touched_bytes = offset + slot->sector_bytes;
    if(slot->erase(slot->ctx, offset, slot->sector_bytes) != 0) {
      return ft_fail(error, "flash erase failed at %lu", (unsigned long)offset);
    }
  }
  if(slot->program(slot->ctx, offset,
                   writer->bytes_of_the_phase.page_being_written,
                   slot->page_bytes) != 0) {
    return ft_fail(error, "flash program failed at %lu", (unsigned long)offset);
  }
  writer->programmed_bytes = offset + slot->page_bytes;
  writer->page_fill_bytes = 0;
  return 0;
}

int32_t sc_slot_add(sc_slot_writer* writer, const uint8_t* data,
                    uint32_t length, ft_err* error) {
  if(is_running(writer) == false || writer->is_reading_back) {
    return ft_fail(error, "no image is being written");
  }
  uint32_t bytes_still_due = writer->image_bytes - writer->received_bytes;
  if(length > bytes_still_due) {
    return end_failed_write(
      writer, ft_fail(error, "more than the image's %lu bytes came",
                      (unsigned long)writer->image_bytes));
  }
  if(length > 0 &&
     writer->sha256->add(writer->sha256->context, data, length) != 0) {
    return end_failed_write(writer, ft_fail(error, "SHA-256 failed"));
  }
  uint32_t page_bytes = writer->slot->page_bytes;
  uint32_t taken = 0;
  while(taken < length) {
    uint32_t room = page_bytes - writer->page_fill_bytes;
    uint32_t left = length - taken;
    uint32_t part = left < room ? left : room;
    memcpy(
      writer->bytes_of_the_phase.page_being_written + writer->page_fill_bytes,
      data + taken, part);
    writer->page_fill_bytes += part;
    taken += part;
    if(writer->page_fill_bytes == page_bytes &&
       program_page(writer, error) != 0) {
      return end_failed_write(writer, -1);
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
    return end_failed_write(
      writer, ft_fail(error, "the image ended after %lu of %lu bytes",
                      (unsigned long)writer->received_bytes,
                      (unsigned long)writer->image_bytes));
  }
  if(writer->page_fill_bytes > 0) {
    uint32_t page_bytes = writer->slot->page_bytes;
    memset(
      writer->bytes_of_the_phase.page_being_written + writer->page_fill_bytes,
      ERASED_BYTE, page_bytes - writer->page_fill_bytes);
    writer->page_fill_bytes = page_bytes;
    if(program_page(writer, error) != 0) return end_failed_write(writer, -1);
  }
  if(writer->sha256->finish(writer->sha256->context, digest) != 0) {
    return end_failed_write(writer, ft_fail(error, "SHA-256 failed"));
  }
  if(memcmp(digest, writer->image_sha256, SC_SHA256_BYTES) != 0) {
    return end_failed_write(
      writer, ft_fail(error, "the image's SHA-256 is not the manifest's"));
  }
  if(writer->sha256->start(writer->sha256->context) != 0) {
    return end_failed_write(writer, ft_fail(error, "SHA-256 did not start"));
  }
  writer->read_back_bytes = 0;
  writer->is_reading_back = true;
  return 0;
}

sc_slot_progress sc_slot_read_back(sc_slot_writer* writer,
                                   uint32_t max_bytes_this_call,
                                   ft_err* error) {
  uint8_t digest[SC_SHA256_BYTES];
  if(is_running(writer) == false || writer->is_reading_back == false) {
    ft_fail(error, "no image is being read back");
    return SC_SLOT_FAILED;
  }
  const sc_flash* slot = writer->slot;
  const sc_sha256* sha256 = writer->sha256;
  uint32_t end = writer->image_bytes;
  if(max_bytes_this_call < end - writer->read_back_bytes) {
    end = writer->read_back_bytes + max_bytes_this_call;
  }
  while(writer->read_back_bytes < end) {
    uint32_t offset = writer->read_back_bytes;
    uint32_t left = end - offset;
    uint32_t part = left < SC_SLOT_PAGE_MAX ? left : SC_SLOT_PAGE_MAX;
    uint8_t* piece = writer->bytes_of_the_phase.piece_being_read_back;
    if(slot->read(slot->ctx, offset, piece, part) != 0) {
      end_failed_write(writer, ft_fail(error, "flash read failed at %lu",
                                       (unsigned long)offset));
      return SC_SLOT_FAILED;
    }
    if(sha256->add(sha256->context, piece, part) != 0) {
      end_failed_write(writer, ft_fail(error, "SHA-256 failed"));
      return SC_SLOT_FAILED;
    }
    writer->read_back_bytes = offset + part;
  }
  if(writer->read_back_bytes < writer->image_bytes) return SC_SLOT_MORE;
  if(sha256->finish(sha256->context, digest) != 0) {
    end_failed_write(writer, ft_fail(error, "SHA-256 failed"));
    return SC_SLOT_FAILED;
  }
  if(memcmp(digest, writer->image_sha256, SC_SHA256_BYTES) != 0) {
    end_failed_write(
      writer, ft_fail(error, "the slot does not read back as the image"));
    return SC_SLOT_FAILED;
  }
  writer->slot = NULL;
  writer->is_reading_back = false;
  return SC_SLOT_DONE;
}
