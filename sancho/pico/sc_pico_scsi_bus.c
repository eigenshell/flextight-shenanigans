/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_pico_scsi_bus.c: the bus ops for the BlueSCSI v2 Desktop 50-pin
 * board (2023.10a) with a Pico 2 W, as an initiator: J10 at Initiator
 * (GPIO18 reads C/D instead of SEL), J11 (ACK_En) on. Plain SIO GPIO, one
 * byte at a time.
 *
 * The pin facts come from the board's schematic (CERN-OHL-S, netlist of
 * hardware/Desktop_50_Pin) and BlueSCSI's pin header; no BlueSCSI code.
 * Every bus line is active low on the cable and every buffer between the
 * cable and the Pico is non-inverting (74LVT125 for the control lines,
 * 74LVT245 for the data bus), so on every GPIO, low = asserted.
 *
 * The control buffers are switched by GPIO27 (target-mode BSY driver):
 * held high, it keeps the target-mode drivers (REQ, C/D, I/O, MSG, BSY)
 * off and, through the 74HC14 U8, turns on the receivers for REQ, C/D,
 * I/O, MSG and the ACK driver. BSY's receiver is always on. The board has
 * no ATN and no RST driver in initiator mode, and it cannot read SEL, ACK,
 * ATN or RST then. GPIO27 is driven high rather than left to its 4.7k
 * pull-up, which only reaches 2.8 V: close to the 74HC14's (5 V) upper
 * threshold.
 *
 * Speed, estimated from the RP2350 build's instructions (not measured):
 * the DATA IN run in sc_pico_scsi.c costs about 100 cycles a byte through
 * these ops, 0.7 us at 150 MHz, so about 1.3-1.5 MB/s before the
 * target's own REQ/ACK response times (unknown for the scanner). DATA
 * OUT and the other phases go a byte per pass of the main loop, about
 * 170 cycles: 0.9 MB/s, enough for the microcode (64 KiB). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/structs/sio.h"
#include "hardware/timer.h"
#include "pico/platform.h"
#include "sc_pico_scsi.h"

/* DB0-DB7 on GPIO 0-7 and DBP on GPIO 8 (through 1k and the 74LVT245s
 * U4/U9) */
#define PIN_DBP 8
#define DATA_PINS 0x1ffu
/* the 74LVT245s' DIR: high = the Pico drives the data bus, low = it
 * reads it (a 1k pull-down keeps it reading until we drive the pin) */
#define PIN_DATA_DIRECTION 9
/* in: C/D (U14, through J10 at Initiator) */
#define PIN_CD 18
/* in: REQ (U13) */
#define PIN_REQ 19
/* in: BSY (U16, receiver always on) */
#define PIN_BSY 20
/* out: SEL (U14 channel 3 has this pin on both its input and its
 * enable: low drives SEL low, high leaves it to the terminators; a 4.7k
 * pull-up keeps it released until we drive the pin) */
#define PIN_SEL 21
/* in: I/O (U13) */
#define PIN_IO 22
/* out: ACK (U16 channel 4, through J11; low = asserted, high = driven
 * released) */
#define PIN_ACK 26
/* out, held high: the target-mode BSY driver, which also switches the
 * board between target and initiator buffers (4.7k pull-up to 2.8 V) */
#define PIN_TARGET_BSY 27
/* in: MSG (U15; ATN shares the pin but its buffer is off in initiator
 * mode) */
#define PIN_MSG 28

/* the pins read_lines reports: the header's line bits are these GPIO
 * numbers (SEL and ACK are our own outputs, so they are left out) */
#define READ_PINS    \
  (DATA_PINS |       \
   (1u << PIN_CD) |  \
   (1u << PIN_REQ) | \
   (1u << PIN_BSY) | \
   (1u << PIN_IO) |  \
   (1u << PIN_MSG))
/* the pins drive_control sets */
#define CONTROL_PINS ((1u << PIN_SEL) | (1u << PIN_ACK))

/* The header's line bits must be this board's GPIO numbers, or
 * read_lines and drive_control below would mix the lines up. */
_Static_assert(SC_PICO_SCSI_LINE_DATA == 0xffu, "DB0-DB7 on GPIO 0-7");
_Static_assert(SC_PICO_SCSI_LINE_PARITY == 1u << 8, "DBP on GPIO 8");
_Static_assert(SC_PICO_SCSI_LINE_CD == 1u << PIN_CD, "C/D");
_Static_assert(SC_PICO_SCSI_LINE_REQ == 1u << PIN_REQ, "REQ");
_Static_assert(SC_PICO_SCSI_LINE_BSY == 1u << PIN_BSY, "BSY");
_Static_assert(SC_PICO_SCSI_LINE_SEL == 1u << PIN_SEL, "SEL");
_Static_assert(SC_PICO_SCSI_LINE_IO == 1u << PIN_IO, "I/O");
_Static_assert(SC_PICO_SCSI_LINE_ACK == 1u << PIN_ACK, "ACK");
_Static_assert(SC_PICO_SCSI_LINE_MSG == 1u << PIN_MSG, "MSG");

/* nanoseconds in a microsecond, and the longest delay done in cycles
 * without overflowing 32 bits */
#define NS_PER_US 1000u
#define CYCLE_DELAY_LIMIT_NS 1000000u

/* system clock cycles per microsecond: bus_open reads the clock; 150 is
 * the RP2350's default until then */
static uint32_t cycles_per_us = 150;

static sc_pico_scsi_bus_ops board_ops;

static uint32_t __not_in_flash_func(read_lines)(void* context) {
  (void)context;
  /* gpio_in has one bit per GPIO, 1 = high = released; flipping every
   * bit makes 1 = asserted, and the line bits are the GPIO numbers */
  return ~sio_hw->gpio_in & READ_PINS;
}

static void __not_in_flash_func(drive_data)(void* context,
                                            uint32_t data_lines) {
  (void)context;
  /* GPIO low = asserted, so the pins get the flipped lines. The TOGL
   * register flips the pins whose bit is 1: old XOR wanted flips exactly
   * those that differ, in one write. */
  uint32_t wanted = ~data_lines & DATA_PINS;
  sio_hw->gpio_togl = (sio_hw->gpio_out ^ wanted) & DATA_PINS;
  /* Pins first, then the buffers' direction: the 1k resistors take the
   * moment both sides drive, and the cable only ever sees our byte. */
  sio_hw->gpio_oe_set = DATA_PINS;
  sio_hw->gpio_set = 1u << PIN_DATA_DIRECTION;
}

static void __not_in_flash_func(release_data)(void* context) {
  (void)context;
  /* The buffers' direction first, so the cable is let go at once. */
  sio_hw->gpio_clr = 1u << PIN_DATA_DIRECTION;
  sio_hw->gpio_oe_clr = DATA_PINS;
}

static void __not_in_flash_func(drive_control)(void* context,
                                               uint32_t control_lines) {
  (void)context;
  /* the line bits are the pins: low asserts, high releases */
  sio_hw->gpio_clr = control_lines & CONTROL_PINS;
  sio_hw->gpio_set = ~control_lines & CONTROL_PINS;
}

static uint32_t __not_in_flash_func(read_clock)(void* context) {
  (void)context;
  return time_us_32();
}

static void __not_in_flash_func(wait_ns)(void* context, uint32_t delay_ns) {
  (void)context;
  if(delay_ns >= CYCLE_DELAY_LIMIT_NS) {
    busy_wait_us_32(delay_ns / NS_PER_US + 1);
    return;
  }
  /* round up: at least delay_ns */
  busy_wait_at_least_cycles((delay_ns * cycles_per_us + NS_PER_US - 1) /
                            NS_PER_US);
}

/* An output pin that starts high (released): the level is set before
 * the pin drives, so it never glitches low (asserted). */
static void open_output_high(uint32_t pin) {
  gpio_init(pin);
  gpio_disable_pulls(pin);
  gpio_put(pin, true);
  gpio_set_dir(pin, GPIO_OUT);
}

static void open_input(uint32_t pin) {
  gpio_init(pin);
  /* every input is driven by a buffer on the board */
  gpio_disable_pulls(pin);
}

const sc_pico_scsi_bus_ops* sc_pico_scsi_bus_open(void (*idle)(void* context)) {
  cycles_per_us = clock_get_hz(clk_sys) / 1000000u;

  /* first the buffer switch: initiator receivers on, target drivers off */
  open_output_high(PIN_TARGET_BSY);
  open_output_high(PIN_SEL);
  open_output_high(PIN_ACK);
  /* the data buffers read; GPIO 0-8 read through them */
  gpio_init(PIN_DATA_DIRECTION);
  gpio_put(PIN_DATA_DIRECTION, false);
  gpio_set_dir(PIN_DATA_DIRECTION, GPIO_OUT);
  for(uint32_t pin = 0; pin <= PIN_DBP; pin++) open_input(pin);
  open_input(PIN_CD);
  open_input(PIN_REQ);
  open_input(PIN_BSY);
  open_input(PIN_IO);
  open_input(PIN_MSG);

  board_ops.context = NULL;
  board_ops.read_lines = read_lines;
  board_ops.drive_data = drive_data;
  board_ops.release_data = release_data;
  board_ops.drive_control = drive_control;
  board_ops.now_us = read_clock;
  board_ops.delay_ns = wait_ns;
  board_ops.idle = idle;
  return &board_ops;
}
