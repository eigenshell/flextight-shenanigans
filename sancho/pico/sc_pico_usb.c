/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <pico/unique_id.h>
#include <stdint.h>
#include <string.h>

#include "sc_pico_usb_net.h"
#include "tusb.h"

#define USB_VENDOR_ID_PID_CODES 0x1209
#define USB_PRODUCT_ID 0x2023
#ifndef SC_PICO_USB_PRODUCT
#define SC_PICO_USB_PRODUCT "Scanner"
#endif
#define USB_MAX_POWER_MA 500

#define ENDPOINT_NOTIFY 0x81
#define ENDPOINT_DATA_OUT 0x02
#define ENDPOINT_DATA_IN 0x82
#define NOTIFY_PACKET_BYTES 8
#define DATA_PACKET_BYTES 64

#define ENDPOINT_NETWORK_NOTIFY 0x83
#define ENDPOINT_NETWORK_OUT 0x04
#define ENDPOINT_NETWORK_IN 0x84
#define NETWORK_NOTIFY_PACKET_BYTES 64
#define NETWORK_PACKET_BYTES 64

typedef enum string_index {
  STRING_LANGUAGE,
  STRING_MANUFACTURER,
  STRING_PRODUCT,
  STRING_SERIAL,
  STRING_INTERFACE,
  STRING_NETWORK_INTERFACE,
  STRING_NETWORK_HOST_MAC,
  STRING_COUNT
} string_index;

enum {
  INTERFACE_CDC_CONTROL,
  INTERFACE_CDC_DATA,
  INTERFACE_NETWORK_CONTROL,
  INTERFACE_NETWORK_DATA,
  INTERFACE_COUNT
};

#define USB_RELEASE_BCD_WITH_A_BOS_DESCRIPTOR 0x0210
#define DEVICE_RELEASE_BCD_BUMPED_SO_WINDOWS_REREADS_THE_DESCRIPTORS 0x0200

#define CONFIGURATION_BYTES \
  (TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_CDC_NCM_DESC_LEN)

static const tusb_desc_device_t device_descriptor = {
  .bLength = sizeof(tusb_desc_device_t),
  .bDescriptorType = TUSB_DESC_DEVICE,
  .bcdUSB = USB_RELEASE_BCD_WITH_A_BOS_DESCRIPTOR,
  .bDeviceClass = TUSB_CLASS_MISC,
  .bDeviceSubClass = MISC_SUBCLASS_COMMON,
  .bDeviceProtocol = MISC_PROTOCOL_IAD,
  .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
  .idVendor = USB_VENDOR_ID_PID_CODES,
  .idProduct = USB_PRODUCT_ID,
  .bcdDevice = DEVICE_RELEASE_BCD_BUMPED_SO_WINDOWS_REREADS_THE_DESCRIPTORS,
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
  TUD_CDC_NCM_DESCRIPTOR(INTERFACE_NETWORK_CONTROL, STRING_NETWORK_INTERFACE,
                         STRING_NETWORK_HOST_MAC, ENDPOINT_NETWORK_NOTIFY,
                         NETWORK_NOTIFY_PACKET_BYTES, ENDPOINT_NETWORK_OUT,
                         ENDPOINT_NETWORK_IN, NETWORK_PACKET_BYTES,
                         CFG_TUD_NET_MTU),
};

static const char* const string_texts[STRING_COUNT] = {
  [STRING_MANUFACTURER] = "Scanner",
  [STRING_PRODUCT] = SC_PICO_USB_PRODUCT,
  [STRING_SERIAL] = NULL,
  [STRING_INTERFACE] = SC_PICO_USB_PRODUCT,
  [STRING_NETWORK_INTERFACE] = "Scanner network",
  [STRING_NETWORK_HOST_MAC] = NULL,
};

#define STRING_MAX_CHARACTERS 32
#define LANGUAGE_ENGLISH_US 0x0409
#define HEX_DIGITS_PER_BYTE 2
#define HOST_MAC_TEXT_BYTES \
  (HEX_DIGITS_PER_BYTE * SC_PICO_USB_NET_MAC_BYTES + 1)

static uint16_t string_descriptor[1 + STRING_MAX_CHARACTERS];

static const uint8_t* descriptor_bytes(const tusb_desc_device_t* descriptor) {
  return (const uint8_t*)descriptor;
}

static uint16_t string_descriptor_header(uint32_t characters) {
  uint32_t length_bytes =
    sizeof string_descriptor[0] + sizeof string_descriptor[0] * characters;
  return (uint16_t)((TUSB_DESC_STRING << 8) | length_bytes);
}

#define VENDOR_REQUEST_MICROSOFT_OS_20 1
#define WINDOWS_ASKS_FOR_THE_MICROSOFT_OS_20_SET_AT_INDEX 7
#define MS_OS_20_SET_HEADER_BYTES 10
#define MS_OS_20_CONFIGURATION_SUBSET_BYTES 8
#define MS_OS_20_FUNCTION_SUBSET_BYTES 8
#define MS_OS_20_COMPATIBLE_ID_BYTES 20
#define MS_OS_20_SINCE_WINDOWS_8_1 0x06030000
#define MS_OS_20_FIRST_CONFIGURATION 0
#define MS_OS_20_RESERVED 0
#define MS_OS_20_FUNCTION_BYTES \
  (MS_OS_20_FUNCTION_SUBSET_BYTES + MS_OS_20_COMPATIBLE_ID_BYTES)
#define MS_OS_20_CONFIGURATION_BYTES \
  (MS_OS_20_CONFIGURATION_SUBSET_BYTES + MS_OS_20_FUNCTION_BYTES)
#define MS_OS_20_SET_BYTES \
  (MS_OS_20_SET_HEADER_BYTES + MS_OS_20_CONFIGURATION_BYTES)
#define BOS_BYTES (TUD_BOS_DESC_LEN + TUD_BOS_MICROSOFT_OS_DESC_LEN)
#define BOS_CAPABILITIES 1
#define COMPATIBLE_ID_WINDOWS_NCM_DRIVER 'W', 'I', 'N', 'N', 'C', 'M', 0, 0
#define SUB_COMPATIBLE_ID_NONE 0, 0, 0, 0, 0, 0, 0, 0

static const uint8_t bos_descriptor[BOS_BYTES] = {
  TUD_BOS_DESCRIPTOR(BOS_BYTES, BOS_CAPABILITIES),
  TUD_BOS_MS_OS_20_DESCRIPTOR(MS_OS_20_SET_BYTES,
                              VENDOR_REQUEST_MICROSOFT_OS_20),
};

static const uint8_t windows_ncm_driver_for_the_network[MS_OS_20_SET_BYTES] = {
  U16_TO_U8S_LE(MS_OS_20_SET_HEADER_BYTES),
  U16_TO_U8S_LE(MS_OS_20_SET_HEADER_DESCRIPTOR),
  U32_TO_U8S_LE(MS_OS_20_SINCE_WINDOWS_8_1),
  U16_TO_U8S_LE(MS_OS_20_SET_BYTES),
  U16_TO_U8S_LE(MS_OS_20_CONFIGURATION_SUBSET_BYTES),
  U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_CONFIGURATION),
  MS_OS_20_FIRST_CONFIGURATION,
  MS_OS_20_RESERVED,
  U16_TO_U8S_LE(MS_OS_20_CONFIGURATION_BYTES),
  U16_TO_U8S_LE(MS_OS_20_FUNCTION_SUBSET_BYTES),
  U16_TO_U8S_LE(MS_OS_20_SUBSET_HEADER_FUNCTION),
  INTERFACE_NETWORK_CONTROL,
  MS_OS_20_RESERVED,
  U16_TO_U8S_LE(MS_OS_20_FUNCTION_BYTES),
  U16_TO_U8S_LE(MS_OS_20_COMPATIBLE_ID_BYTES),
  U16_TO_U8S_LE(MS_OS_20_FEATURE_COMPATBLE_ID),
  COMPATIBLE_ID_WINDOWS_NCM_DRIVER,
  SUB_COMPATIBLE_ID_NONE,
};

static void* bytes_the_control_transfer_only_reads(const uint8_t* bytes) {
  return (void*)(uintptr_t)bytes;
}

static bool is_microsoft_os_20_request(const tusb_control_request_t* request) {
  return request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR &&
         request->bRequest == VENDOR_REQUEST_MICROSOFT_OS_20 &&
         request->wIndex == WINDOWS_ASKS_FOR_THE_MICROSOFT_OS_20_SET_AT_INDEX;
}

const uint8_t* tud_descriptor_bos_cb(void) { return bos_descriptor; }

bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage,
                                const tusb_control_request_t* request) {
  if(stage != CONTROL_STAGE_SETUP) return true;
  if(is_microsoft_os_20_request(request) == false) return false;
  return tud_control_xfer(
    rhport, request,
    bytes_the_control_transfer_only_reads(windows_ncm_driver_for_the_network),
    sizeof windows_ncm_driver_for_the_network);
}

static void write_host_mac_as_hex(char text[HOST_MAC_TEXT_BYTES]) {
  static const char hex_upper[] = "0123456789ABCDEF";
  uint8_t mac[SC_PICO_USB_NET_MAC_BYTES];
  sc_pico_usb_net_host_mac(mac);
  for(uint32_t i = 0; i < SC_PICO_USB_NET_MAC_BYTES; i++) {
    text[HEX_DIGITS_PER_BYTE * i] = hex_upper[mac[i] >> 4];
    text[HEX_DIGITS_PER_BYTE * i + 1] = hex_upper[mac[i] & 0x0f];
  }
  text[HEX_DIGITS_PER_BYTE * SC_PICO_USB_NET_MAC_BYTES] = '\0';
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
    char host_mac[HOST_MAC_TEXT_BYTES];
    const char* text = string_texts[index];
    if(index == STRING_SERIAL) {
      pico_get_unique_board_id_string(serial, sizeof serial);
      text = serial;
    }
    if(index == STRING_NETWORK_HOST_MAC) {
      write_host_mac_as_hex(host_mac);
      text = host_mac;
    }
    characters = (uint32_t)strlen(text);
    if(characters > STRING_MAX_CHARACTERS) characters = STRING_MAX_CHARACTERS;
    for(uint32_t i = 0; i < characters; i++)
      string_descriptor[1 + i] = (uint8_t)text[i];
  }
  string_descriptor[0] = string_descriptor_header(characters);
  return string_descriptor;
}
