/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdint.h>
#include <string.h>

#include "ft_bus_watchdog.h"
#include "test/ftest.h"

#define CAVE_AT 0xE000u
#define TICK_HOOK_IP 0xCD14u
#define SCSI_HOOK_IP 0xCD4Bu
#define TICK_INSTALL_AT 0x1EC8u
#define SCSI_INSTALL_AT 0x1EAAu
#define TICK_ISR_AT 0x2F61u
#define SCSI_ISR_AT 0x275Fu
#define STATE_IDLE_STORE_AT 0x27CEu
#define ISR_IP_IN_INSTALL 6u
#define SITE_COUNT 3u

static const uint8_t cave_assembled_by_gnu_as_at_312f_cd10[] = {
  0x00, 0x00, 0x00, 0x00, 0x50, 0x1e, 0xb8, 0x00, 0x40, 0x8e, 0xd8, 0x83,
  0x3e, 0x36, 0x8f, 0x02, 0x74, 0x16, 0x2e, 0x83, 0x06, 0x10, 0xcd, 0x01,
  0x2e, 0x83, 0x16, 0x12, 0xcd, 0x00, 0x2e, 0x83, 0x3e, 0x12, 0xcd, 0x01,
  0x73, 0x26, 0xeb, 0x0e, 0x2e, 0xc7, 0x06, 0x10, 0xcd, 0x00, 0x00, 0x2e,
  0xc7, 0x06, 0x12, 0xcd, 0x00, 0x00, 0x1f, 0x58, 0xe9, 0x26, 0x4f, 0x2e,
  0xc7, 0x06, 0x10, 0xcd, 0x00, 0x00, 0x2e, 0xc7, 0x06, 0x12, 0xcd, 0x00,
  0x00, 0xe9, 0x13, 0x47, 0xba, 0x23, 0x03, 0xb0, 0x02, 0xee, 0xba, 0x43,
  0xf0, 0xb0, 0x70, 0xee, 0xba, 0x21, 0xf0, 0xb0, 0xff, 0xee, 0xba, 0xa1,
  0xf0, 0xb0, 0xff, 0xee, 0xba, 0xa0, 0xf0, 0xb0, 0x20, 0xee, 0xba, 0x20,
  0xf0, 0xb0, 0x20, 0xee, 0x2e, 0xc7, 0x06, 0x10, 0xcd, 0x00, 0x00, 0x2e,
  0xc7, 0x06, 0x12, 0xcd, 0x00, 0x00, 0xea, 0xf0, 0xff, 0x00, 0xf0};

static const uint8_t push_irq10_segment_tick_isr[] = {0x6a, 0x0a, 0x68, 0x2f,
                                                      0x31, 0x68, 0x71, 0x1c};
static const uint8_t push_irq13_segment_scsi_isr[] = {0x6a, 0x0d, 0x68, 0x2f,
                                                      0x31, 0x68, 0x6f, 0x14};
static const uint8_t pushad[] = {0x66, 0x60};
static const uint8_t mov_scsi_state_idle[] = {0xc7, 0x06, 0x36,
                                              0x8f, 0x02, 0x00};

static uint8_t image[FT_BUS_WATCHDOG_IMAGE_BYTES];
static uint8_t uploaded[FT_BUS_WATCHDOG_IMAGE_BYTES];

static void make_image_shaped_like_m333(void) {
  for(uint32_t index = 0; index < sizeof image; index++) {
    image[index] = (uint8_t)((index * 7u + 3u) ^ (index >> 8));
  }
  memset(image + CAVE_AT, 0xff, 0x2000);
  memcpy(image + TICK_INSTALL_AT, push_irq10_segment_tick_isr,
         sizeof push_irq10_segment_tick_isr);
  memcpy(image + SCSI_INSTALL_AT, push_irq13_segment_scsi_isr,
         sizeof push_irq13_segment_scsi_isr);
  memcpy(image + TICK_ISR_AT, pushad, sizeof pushad);
  memcpy(image + SCSI_ISR_AT, pushad, sizeof pushad);
  memcpy(image + STATE_IDLE_STORE_AT, mov_scsi_state_idle,
         sizeof mov_scsi_state_idle);
}

static bool upload_every_chunk(void) {
  memcpy(uploaded, image, sizeof uploaded);
  bool is_added = true;
  for(uint32_t chunk = 0; chunk < FT_UPLOAD_CHUNK_COUNT; chunk++) {
    uint8_t* code = uploaded + chunk * FT_UPLOAD_CHUNK_BYTES;
    if(ft_add_bus_watchdog_to_chunk(image, chunk, code) == false) {
      is_added = false;
    }
  }
  return is_added;
}

static uint16_t word_at(const uint8_t* bytes, uint32_t at) {
  return (uint16_t)(bytes[at] | (bytes[at + 1] << 8));
}

static void test_cave_matches_the_gnu_as_build_and_vectors_point_into_it(void) {
  make_image_shaped_like_m333();
  CHECK(ft_can_add_bus_watchdog(image));
  CHECK(upload_every_chunk());
  CHECK(memcmp(uploaded + CAVE_AT, cave_assembled_by_gnu_as_at_312f_cd10,
               sizeof cave_assembled_by_gnu_as_at_312f_cd10) == 0);
  CHECK(word_at(uploaded, TICK_INSTALL_AT + ISR_IP_IN_INSTALL) == TICK_HOOK_IP);
  CHECK(word_at(uploaded, SCSI_INSTALL_AT + ISR_IP_IN_INSTALL) == SCSI_HOOK_IP);
}

static void test_only_the_three_sites_change(void) {
  make_image_shaped_like_m333();
  CHECK(upload_every_chunk());
  uint32_t sites[SITE_COUNT][2] = {
    {TICK_INSTALL_AT + ISR_IP_IN_INSTALL, 2},
    {SCSI_INSTALL_AT + ISR_IP_IN_INSTALL, 2},
    {CAVE_AT, sizeof cave_assembled_by_gnu_as_at_312f_cd10}};
  for(uint32_t at = 0; at < sizeof image; at++) {
    bool is_site = false;
    for(uint32_t site = 0; site < SITE_COUNT; site++) {
      if(at >= sites[site][0] && at < sites[site][0] + sites[site][1]) {
        is_site = true;
      }
    }
    if(is_site == false) CHECK(uploaded[at] == image[at]);
  }
}

static void test_refuses_an_image_that_breaks_any_assumption(void) {
  const uint32_t broken_at[] = {TICK_INSTALL_AT + ISR_IP_IN_INSTALL,
                                SCSI_INSTALL_AT,
                                TICK_ISR_AT,
                                SCSI_ISR_AT + 1,
                                STATE_IDLE_STORE_AT + 4,
                                CAVE_AT + 100};
  for(uint32_t index = 0; index < sizeof broken_at / sizeof broken_at[0];
      index++) {
    make_image_shaped_like_m333();
    image[broken_at[index]] ^= 0x01;
    CHECK(ft_can_add_bus_watchdog(image) == false);
    CHECK(upload_every_chunk() == false);
    CHECK(memcmp(uploaded, image, sizeof image) == 0);
  }
}

static void test_refuses_bad_arguments(void) {
  make_image_shaped_like_m333();
  uint8_t chunk[FT_UPLOAD_CHUNK_BYTES];
  CHECK(ft_can_add_bus_watchdog(NULL) == false);
  CHECK(ft_add_bus_watchdog_to_chunk(NULL, 0, chunk) == false);
  CHECK(ft_add_bus_watchdog_to_chunk(image, FT_UPLOAD_CHUNK_COUNT, chunk) ==
        false);
  CHECK(ft_add_bus_watchdog_to_chunk(image, 0, NULL) == false);
}

int main(void) {
  test_cave_matches_the_gnu_as_build_and_vectors_point_into_it();
  test_only_the_three_sites_change();
  test_refuses_an_image_that_breaks_any_assumption();
  test_refuses_bad_arguments();
  return TEST_DONE();
}
