/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/structs/sio.h"
#include "hardware/timer.h"
#include "pico/platform.h"
#include "sc_pico_scsi.h"

#define PIN_DBP 8
#define DATA_PINS 0x1ffu
#define PIN_DATA_DRIVES_CABLE_WHEN_HIGH 9
#define PIN_CD 18
#define PIN_REQ 19
#define PIN_BSY 20
#define PIN_SEL 21
#define PIN_IO 22
#define PIN_ACK 26
#define PIN_INITIATOR_MODE_WHEN_HIGH 27
#define PIN_MSG 28

#define READ_PINS    \
  (DATA_PINS |       \
   (1u << PIN_CD) |  \
   (1u << PIN_REQ) | \
   (1u << PIN_BSY) | \
   (1u << PIN_IO) |  \
   (1u << PIN_MSG))
#define CONTROL_PINS ((1u << PIN_SEL) | (1u << PIN_ACK))

_Static_assert(SC_PICO_SCSI_LINE_DATA == 0xffu, "DB0-DB7 on GPIO 0-7");
_Static_assert(SC_PICO_SCSI_LINE_PARITY == 1u << 8, "DBP on GPIO 8");
_Static_assert(SC_PICO_SCSI_LINE_CD == 1u << PIN_CD, "C/D");
_Static_assert(SC_PICO_SCSI_LINE_REQ == 1u << PIN_REQ, "REQ");
_Static_assert(SC_PICO_SCSI_LINE_BSY == 1u << PIN_BSY, "BSY");
_Static_assert(SC_PICO_SCSI_LINE_SEL == 1u << PIN_SEL, "SEL");
_Static_assert(SC_PICO_SCSI_LINE_IO == 1u << PIN_IO, "I/O");
_Static_assert(SC_PICO_SCSI_LINE_ACK == 1u << PIN_ACK, "ACK");
_Static_assert(SC_PICO_SCSI_LINE_MSG == 1u << PIN_MSG, "MSG");

#define NS_PER_US 1000u
#define LONGEST_CYCLE_COUNTED_DELAY_NS 1000000u
#define DEFAULT_SYSTEM_CLOCK_MHZ 150

static uint32_t system_clock_cycles_per_us = DEFAULT_SYSTEM_CLOCK_MHZ;

static sc_pico_scsi_bus_ops board_ops;

__force_inline static uint32_t asserted_lines_of_gpio_levels(uint32_t levels) {
  return ~levels;
}

__force_inline static uint32_t gpio_levels_of_asserted_lines(uint32_t lines) {
  return ~lines;
}

__force_inline static uint32_t pins_differing_from(uint32_t wanted_levels) {
  return sio_hw->gpio_out ^ wanted_levels;
}

__force_inline static uint32_t divide_rounding_up(uint32_t dividend,
                                                  uint32_t divisor) {
  return (dividend + divisor - 1) / divisor;
}

static uint32_t __not_in_flash_func(read_asserted_lines)(void* context) {
  (void)context;
  return asserted_lines_of_gpio_levels(sio_hw->gpio_in) & READ_PINS;
}

static void __not_in_flash_func(drive_data)(void* context,
                                            uint32_t data_lines) {
  (void)context;
  uint32_t wanted_levels =
    gpio_levels_of_asserted_lines(data_lines) & DATA_PINS;
  sio_hw->gpio_togl = pins_differing_from(wanted_levels) & DATA_PINS;
  sio_hw->gpio_oe_set = DATA_PINS;
  sio_hw->gpio_set = 1u << PIN_DATA_DRIVES_CABLE_WHEN_HIGH;
}

static void __not_in_flash_func(release_data)(void* context) {
  (void)context;
  sio_hw->gpio_clr = 1u << PIN_DATA_DRIVES_CABLE_WHEN_HIGH;
  sio_hw->gpio_oe_clr = DATA_PINS;
}

static void __not_in_flash_func(drive_control)(void* context,
                                               uint32_t control_lines) {
  (void)context;
  sio_hw->gpio_clr = control_lines & CONTROL_PINS;
  sio_hw->gpio_set = ~control_lines & CONTROL_PINS;
}

static uint32_t __not_in_flash_func(read_clock)(void* context) {
  (void)context;
  return time_us_32();
}

static void __not_in_flash_func(wait_ns)(void* context, uint32_t delay_ns) {
  (void)context;
  if(delay_ns >= LONGEST_CYCLE_COUNTED_DELAY_NS) {
    busy_wait_us_32(delay_ns / NS_PER_US + 1);
    return;
  }
  busy_wait_at_least_cycles(
    divide_rounding_up(delay_ns * system_clock_cycles_per_us, NS_PER_US));
}

static void open_output_high_without_glitch(uint32_t pin) {
  gpio_init(pin);
  gpio_disable_pulls(pin);
  gpio_put(pin, true);
  gpio_set_dir(pin, GPIO_OUT);
}

static void open_buffer_driven_input(uint32_t pin) {
  gpio_init(pin);
  gpio_disable_pulls(pin);
}

const sc_pico_scsi_bus_ops* sc_pico_scsi_bus_open(void (*idle)(void* context)) {
  system_clock_cycles_per_us = clock_get_hz(clk_sys) / 1000000u;

  open_output_high_without_glitch(PIN_INITIATOR_MODE_WHEN_HIGH);
  open_output_high_without_glitch(PIN_SEL);
  open_output_high_without_glitch(PIN_ACK);
  gpio_init(PIN_DATA_DRIVES_CABLE_WHEN_HIGH);
  gpio_put(PIN_DATA_DRIVES_CABLE_WHEN_HIGH, false);
  gpio_set_dir(PIN_DATA_DRIVES_CABLE_WHEN_HIGH, GPIO_OUT);
  for(uint32_t pin = 0; pin <= PIN_DBP; pin++) open_buffer_driven_input(pin);
  open_buffer_driven_input(PIN_CD);
  open_buffer_driven_input(PIN_REQ);
  open_buffer_driven_input(PIN_BSY);
  open_buffer_driven_input(PIN_IO);
  open_buffer_driven_input(PIN_MSG);

  board_ops.context = NULL;
  board_ops.read_asserted_lines = read_asserted_lines;
  board_ops.drive_data = drive_data;
  board_ops.release_data = release_data;
  board_ops.drive_control = drive_control;
  board_ops.now_us = read_clock;
  board_ops.delay_ns = wait_ns;
  board_ops.idle_that_never_touches_the_bus = idle;
  return &board_ops;
}
