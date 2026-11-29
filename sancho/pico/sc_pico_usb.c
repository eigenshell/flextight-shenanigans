/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The firmware's USB identity: one CDC ACM serial port, VID:PID
 * 1209:2023, product "Sancho Bridge". Hosts find the bridge by that
 * product string (sbtool.py, ftio's io_scsi_bridge.c), so it must not
 * change. TinyUSB asks for each descriptor through the three callbacks
 * below; nothing else lives here. */
#include <pico/unique_id.h>
#include <stdint.h>
#include <string.h>

#include "tusb.h"

/* pid.codes' shared VID and the bridge's product id */
#define USB_VENDOR_ID 0x1209
#define USB_PRODUCT_ID 0x2023
/* the firmware's USB release, binary-coded decimal (1.00) */
#define USB_DEVICE_RELEASE 0x0100
/* the product's name: the bridge's, which hosts look for; the server
 * firmware's port is its log only, named apart so no host takes it for
 * a bridge */
#ifndef SC_PICO_USB_PRODUCT
#define SC_PICO_USB_PRODUCT "Sancho Bridge"
#endif
/* what the bridge may draw from the port, in mA (the board, Pico and
 * radio; the SCSI terminators run from the same 5 V) */
#define USB_POWER_MA 500

/* the serial port's endpoints: notifications in, data out, data in */
#define ENDPOINT_NOTIFY 0x81
#define ENDPOINT_DATA_OUT 0x02
#define ENDPOINT_DATA_IN 0x82
#define NOTIFY_PACKET_BYTES 8
#define DATA_PACKET_BYTES 64

/* the strings, by index; 0 is the language list */
typedef enum string_index {
  STRING_LANGUAGE,
  STRING_MANUFACTURER,
  STRING_PRODUCT,
  STRING_SERIAL,
  STRING_INTERFACE,
  STRING_COUNT
} string_index;

/* the interfaces: CDC uses two (control, data) */
enum { INTERFACE_CDC_CONTROL, INTERFACE_CDC_DATA, INTERFACE_COUNT };

#define CONFIGURATION_BYTES (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

/* A CDC device with an interface association (class 0xEF, subclass 2,
 * protocol 1), as Linux and Windows expect for a composite-style CDC. */
static const tusb_desc_device_t device_descriptor = {
  .bLength = sizeof(tusb_desc_device_t),
  .bDescriptorType = TUSB_DESC_DEVICE,
  .bcdUSB = 0x0200,
  .bDeviceClass = TUSB_CLASS_MISC,
  .bDeviceSubClass = MISC_SUBCLASS_COMMON,
  .bDeviceProtocol = MISC_PROTOCOL_IAD,
  .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
  .idVendor = USB_VENDOR_ID,
  .idProduct = USB_PRODUCT_ID,
  .bcdDevice = USB_DEVICE_RELEASE,
  .iManufacturer = STRING_MANUFACTURER,
  .iProduct = STRING_PRODUCT,
  .iSerialNumber = STRING_SERIAL,
  .bNumConfigurations = 1,
};

static const uint8_t configuration_descriptor[CONFIGURATION_BYTES] = {
  TUD_CONFIG_DESCRIPTOR(1, INTERFACE_COUNT, 0, CONFIGURATION_BYTES, 0,
                        USB_POWER_MA),
  TUD_CDC_DESCRIPTOR(INTERFACE_CDC_CONTROL, STRING_INTERFACE, ENDPOINT_NOTIFY,
                     NOTIFY_PACKET_BYTES, ENDPOINT_DATA_OUT, ENDPOINT_DATA_IN,
                     DATA_PACKET_BYTES),
};

/* the text strings; the serial number is the RP2350's unique id */
static const char* const string_texts[STRING_COUNT] = {
  [STRING_MANUFACTURER] = "Sancho",
  [STRING_PRODUCT] = SC_PICO_USB_PRODUCT,
  [STRING_SERIAL] = NULL,
  [STRING_INTERFACE] = SC_PICO_USB_PRODUCT,
};

/* a string descriptor's longest text, in characters */
#define STRING_MAX_CHARACTERS 32
/* US English, the only language */
#define LANGUAGE_ENGLISH_US 0x0409

/* one string descriptor: a header word, then UTF-16 characters */
static uint16_t string_descriptor[1 + STRING_MAX_CHARACTERS];

const uint8_t* tud_descriptor_device_cb(void) {
  /* safe: TinyUSB reads the descriptor's bytes as they lie */
  return (const uint8_t*)&device_descriptor;
}

const uint8_t* tud_descriptor_configuration_cb(uint8_t index) {
  (void)index;
  return configuration_descriptor;
}

const uint16_t* tud_descriptor_string_cb(uint8_t index, uint16_t language) {
  (void)language;
  uint32_t characters = 0;
  if(index == STRING_LANGUAGE) {
    string_descriptor[1] = LANGUAGE_ENGLISH_US;
    characters = 1;
  } else {
    if(index >= STRING_COUNT) return NULL;
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    const char* text = string_texts[index];
    if(index == STRING_SERIAL) {
      pico_get_unique_board_id_string(serial, sizeof serial);
      text = serial;
    }
    characters = (uint32_t)strlen(text);
    if(characters > STRING_MAX_CHARACTERS) characters = STRING_MAX_CHARACTERS;
    /* ASCII to UTF-16: each character becomes a 16-bit unit */
    for(uint32_t i = 0; i < characters; i++)
      string_descriptor[1 + i] = (uint8_t)text[i];
  }
  /* The first word: the descriptor type in the high byte, its length in
   * bytes (this word and two per character) in the low byte. */
  string_descriptor[0] =
    (uint16_t)((TUSB_DESC_STRING << 8) | (2 * characters + 2));
  return string_descriptor;
}
