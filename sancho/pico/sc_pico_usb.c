/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <pico/unique_id.h>
#include <stdint.h>
#include <string.h>

#include "tusb.h"

#define USB_VENDOR_ID_PID_CODES 0x1209
#define USB_PRODUCT_ID 0x2023
#define USB_DEVICE_RELEASE_BCD 0x0100
#ifndef SC_PICO_USB_PRODUCT
#define SC_PICO_USB_PRODUCT "Sancho Bridge"
#endif
#define USB_MAX_POWER_MA 500

#define ENDPOINT_NOTIFY 0x81
#define ENDPOINT_DATA_OUT 0x02
#define ENDPOINT_DATA_IN 0x82
#define NOTIFY_PACKET_BYTES 8
#define DATA_PACKET_BYTES 64

typedef enum string_index {
  STRING_LANGUAGE,
  STRING_MANUFACTURER,
  STRING_PRODUCT,
  STRING_SERIAL,
  STRING_INTERFACE,
  STRING_COUNT
} string_index;

enum { INTERFACE_CDC_CONTROL, INTERFACE_CDC_DATA, INTERFACE_COUNT };

#define CONFIGURATION_BYTES (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN)

static const tusb_desc_device_t device_descriptor = {
  .bLength = sizeof(tusb_desc_device_t),
  .bDescriptorType = TUSB_DESC_DEVICE,
  .bcdUSB = 0x0200,
  .bDeviceClass = TUSB_CLASS_MISC,
  .bDeviceSubClass = MISC_SUBCLASS_COMMON,
  .bDeviceProtocol = MISC_PROTOCOL_IAD,
  .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
  .idVendor = USB_VENDOR_ID_PID_CODES,
  .idProduct = USB_PRODUCT_ID,
  .bcdDevice = USB_DEVICE_RELEASE_BCD,
  .iManufacturer = STRING_MANUFACTURER,
  .iProduct = STRING_PRODUCT,
  .iSerialNumber = STRING_SERIAL,
  .bNumConfigurations = 1,
};

static const uint8_t configuration_descriptor[CONFIGURATION_BYTES] = {
  TUD_CONFIG_DESCRIPTOR(1, INTERFACE_COUNT, 0, CONFIGURATION_BYTES, 0,
                        USB_MAX_POWER_MA),
  TUD_CDC_DESCRIPTOR(INTERFACE_CDC_CONTROL, STRING_INTERFACE, ENDPOINT_NOTIFY,
                     NOTIFY_PACKET_BYTES, ENDPOINT_DATA_OUT, ENDPOINT_DATA_IN,
                     DATA_PACKET_BYTES),
};

static const char* const string_texts[STRING_COUNT] = {
  [STRING_MANUFACTURER] = "Sancho",
  [STRING_PRODUCT] = SC_PICO_USB_PRODUCT,
  [STRING_SERIAL] = NULL,
  [STRING_INTERFACE] = SC_PICO_USB_PRODUCT,
};

#define STRING_MAX_CHARACTERS 32
#define LANGUAGE_ENGLISH_US 0x0409

static uint16_t string_descriptor[1 + STRING_MAX_CHARACTERS];

static const uint8_t* descriptor_bytes(const tusb_desc_device_t* descriptor) {
  return (const uint8_t*)descriptor;
}

static uint16_t string_descriptor_header(uint32_t characters) {
  uint32_t length_bytes =
    sizeof string_descriptor[0] + sizeof string_descriptor[0] * characters;
  return (uint16_t)((TUSB_DESC_STRING << 8) | length_bytes);
}

const uint8_t* tud_descriptor_device_cb(void) {
  return descriptor_bytes(&device_descriptor);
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
    for(uint32_t i = 0; i < characters; i++)
      string_descriptor[1 + i] = (uint8_t)text[i];
  }
  string_descriptor[0] = string_descriptor_header(characters);
  return string_descriptor;
}
