/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_setup.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_config.h"
#include "sc_portal_page.h"
#include "sc_record.h"

#define PORTAL_URL "http://" SC_SETUP_AP_ADDRESS "/setup"
#define AP_HOST_WITH_PORT SC_SETUP_AP_ADDRESS ":80"
#define JSON_TYPE "application/json"
#define HTML_TYPE "text/html; charset=utf-8"
#define TEXT_TYPE "text/plain"
#define JOIN_KEY_MAX_WITH_NUL 8
#define CLOSING_BRACKETS_BYTES 2
#define FIRST_PRINTABLE 0x20
#define DELETE_CHARACTER 0x7F
#define HIGH_SURROGATE_FIRST 0xD800
#define HIGH_SURROGATE_LAST 0xDBFF
#define LOW_SURROGATE_FIRST 0xDC00
#define LOW_SURROGATE_LAST 0xDFFF
#define LAST_CODE_POINT 0x10FFFF
#define FIRST_SUPPLEMENTARY_CODE_POINT 0x10000
#define BITS_PER_SURROGATE_HALF 10
#define UTF8_TWO_BYTE_LEAD 0xC0
#define UTF8_THREE_BYTE_LEAD 0xE0
#define UTF8_FOUR_BYTE_LEAD 0xF0
#define UTF8_CONTINUATION_TAG 0x80
#define UTF8_CONTINUATION_TAG_MASK 0xC0
#define UTF8_CONTINUATION_VALUE_MASK 0x3F
#define UTF8_BITS_PER_CONTINUATION 6
#define HEX_DIGIT_BITS 4
#define LOW_NIBBLE_MASK 0x0F

static const char hex_digits[] = "0123456789abcdef";

typedef struct writer {
  uint8_t* buffer;
  uint32_t capacity;
  uint32_t length;
  bool is_full;
} writer;

static writer start_writer(uint8_t* buffer, uint32_t capacity) {
  writer w = {buffer, capacity, 0, false};
  return w;
}

static void put_bytes(writer* w, const char* bytes, size_t length) {
  if(w->is_full) return;
  if(length > w->capacity - w->length) {
    w->is_full = true;
    return;
  }
  memcpy(w->buffer + w->length, bytes, length);
  w->length += (uint32_t)length;
}

static void put_character(writer* w, char character) {
  put_bytes(w, &character, 1);
}

static void put_text(writer* w, const char* text) {
  put_bytes(w, text, strlen(text));
}

static uint32_t get_magnitude_even_of_int32_min(int32_t value) {
  uint32_t as_unsigned = (uint32_t)value;
  return value < 0 ? 0u - as_unsigned : as_unsigned;
}

static void put_decimal(writer* w, int32_t value) {
  char digits[12];
  uint32_t count = 0;
  uint32_t magnitude = get_magnitude_even_of_int32_min(value);
  do {
    digits[count] = (char)('0' + magnitude % 10);
    count++;
    magnitude = magnitude / 10;
  } while(magnitude > 0);
  if(value < 0) put_character(w, '-');
  while(count > 0) {
    count--;
    put_character(w, digits[count]);
  }
}

static void put_hex_byte(writer* w, uint8_t byte) {
  put_character(w, hex_digits[byte >> HEX_DIGIT_BITS]);
  put_character(w, hex_digits[byte & LOW_NIBBLE_MASK]);
}

static void put_json_string(writer* w, const char* text) {
  put_character(w, '"');
  for(const char* at = text; *at != 0; at++) {
    uint8_t byte = *at;
    if(byte == '"' || byte == '\\') {
      put_character(w, '\\');
      put_character(w, *at);
    } else if(byte < FIRST_PRINTABLE || byte == DELETE_CHARACTER) {
      put_text(w, "\\u00");
      put_hex_byte(w, byte);
    } else {
      put_character(w, *at);
    }
  }
  put_character(w, '"');
}

static void put_dotted_address(writer* w, const uint8_t ipv4[4]) {
  for(uint32_t i = 0; i < 4; i++) {
    if(i > 0) put_character(w, '.');
    put_decimal(w, ipv4[i]);
  }
}

static void put_quoted_https_url(writer* w, const uint8_t ipv4[4]) {
  put_text(w, "\"https://");
  put_dotted_address(w, ipv4);
  put_text(w, "/\"");
}

static const char* get_state_word(sc_setup_state state) {
  switch(state) {
    case SC_SETUP_IDLE:
      return "idle";
    case SC_SETUP_JOINING:
      return "joining";
    case SC_SETUP_CONNECTED:
      return "connected";
    case SC_SETUP_FAILED:
      return "failed";
    case SC_SETUP_DONE:
      return "done";
  }
  return "idle";
}

static const char* get_reason_word(sc_setup_reason reason) {
  switch(reason) {
    case SC_SETUP_REASON_NONE:
      return "";
    case SC_SETUP_REASON_PASSWORD:
      return "password";
    case SC_SETUP_REASON_NO_NETWORK:
      return "no_network";
    case SC_SETUP_REASON_NO_DHCP:
      return "no_dhcp";
    case SC_SETUP_REASON_TIMEOUT:
      return "timeout";
    case SC_SETUP_REASON_OTHER:
      return "other";
  }
  return "other";
}

static const char* get_kind_word(sc_setup_kind kind) {
  switch(kind) {
    case SC_SETUP_SELF_FLASHED:
      return "self-flashed";
    case SC_SETUP_LICENSED:
      return "licensed";
  }
  return "self-flashed";
}

static const char* get_auth_word(sc_setup_auth auth) {
  switch(auth) {
    case SC_SETUP_AUTH_OPEN:
      return "open";
    case SC_SETUP_AUTH_WPA:
      return "wpa";
    case SC_SETUP_AUTH_WPA2:
      return "wpa2";
    case SC_SETUP_AUTH_WPA3:
      return "wpa3";
  }
  return "wpa2";
}

static uint32_t get_utf8_sequence_length_or_0(uint8_t lead) {
  if(lead < UTF8_CONTINUATION_TAG) return 1;
  if((lead & 0xE0) == UTF8_TWO_BYTE_LEAD) return 2;
  if((lead & 0xF0) == UTF8_THREE_BYTE_LEAD) return 3;
  if((lead & 0xF8) == UTF8_FOUR_BYTE_LEAD) return 4;
  return 0;
}

static bool is_utf8_continuation(uint8_t byte) {
  return (byte & UTF8_CONTINUATION_TAG_MASK) == UTF8_CONTINUATION_TAG;
}

static uint32_t append_continuation_bits(uint32_t code, uint8_t continuation) {
  return (code << UTF8_BITS_PER_CONTINUATION) |
         (continuation & UTF8_CONTINUATION_VALUE_MASK);
}

static bool is_well_formed_utf8(const char* text, uint32_t length) {
  static const uint8_t lead_value_mask_by_length[5] = {0, 0x7F, 0x1F, 0x0F,
                                                       0x07};
  static const uint32_t smallest_code_point_by_length[5] = {0, 0, 0x80, 0x800,
                                                            0x10000};
  uint32_t i = 0;
  while(i < length) {
    uint8_t lead = text[i];
    uint32_t sequence = get_utf8_sequence_length_or_0(lead);
    if(sequence == 0 || length - i < sequence) return false;
    uint32_t code = lead & lead_value_mask_by_length[sequence];
    for(uint32_t k = 1; k < sequence; k++) {
      uint8_t next = text[i + k];
      if(is_utf8_continuation(next) == false) return false;
      code = append_continuation_bits(code, next);
    }
    if(sequence > 1 && code < smallest_code_point_by_length[sequence])
      return false;
    if(code > LAST_CODE_POINT) return false;
    if(code >= HIGH_SURROGATE_FIRST && code <= LOW_SURROGATE_LAST) return false;
    i += sequence;
  }
  return true;
}

typedef struct reader {
  const char* next_byte;
  const char* past_end;
} reader;

typedef enum string_read {
  STRING_READ,
  STRING_TOO_LONG,
  STRING_BAD
} string_read;

typedef enum join_key { KEY_SSID, KEY_PSK, KEY_NAME, KEY_UNKNOWN } join_key;

static void skip_space(reader* r) {
  while(r->next_byte < r->past_end && (*r->next_byte == ' ' ||
                                       *r->next_byte == '\t' ||
                                       *r->next_byte == '\n' ||
                                       *r->next_byte == '\r'))
    r->next_byte++;
}

static bool skip_space_and_take(reader* r, char c) {
  skip_space(r);
  if(r->next_byte < r->past_end && *r->next_byte == c) {
    r->next_byte++;
    return true;
  }
  return false;
}

static int32_t get_hex_value(uint8_t c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static int32_t read_hex4(reader* r) {
  if(r->past_end - r->next_byte < 4) return -1;
  int32_t value = 0;
  for(uint32_t i = 0; i < 4; i++) {
    int32_t digit = get_hex_value(r->next_byte[i]);
    if(digit < 0) return -1;
    value = (value << HEX_DIGIT_BITS) | digit;
  }
  r->next_byte += 4;
  return value;
}

static uint8_t get_continuation_byte(uint32_t code,
                                     uint32_t continuations_after) {
  uint32_t bits = code >> (UTF8_BITS_PER_CONTINUATION * continuations_after);
  return (uint8_t)(UTF8_CONTINUATION_TAG |
                   (bits & UTF8_CONTINUATION_VALUE_MASK));
}

static bool append_utf8(char* out, uint32_t capacity, uint32_t* count,
                        uint32_t code) {
  uint8_t bytes[4];
  uint32_t length = 0;
  if(code < 0x80) {
    bytes[0] = (uint8_t)code;
    length = 1;
  } else if(code < 0x800) {
    bytes[0] = (uint8_t)(UTF8_TWO_BYTE_LEAD | (code >> 6));
    bytes[1] = get_continuation_byte(code, 0);
    length = 2;
  } else if(code < 0x10000) {
    bytes[0] = (uint8_t)(UTF8_THREE_BYTE_LEAD | (code >> 12));
    bytes[1] = get_continuation_byte(code, 1);
    bytes[2] = get_continuation_byte(code, 0);
    length = 3;
  } else {
    bytes[0] = (uint8_t)(UTF8_FOUR_BYTE_LEAD | (code >> 18));
    bytes[1] = get_continuation_byte(code, 2);
    bytes[2] = get_continuation_byte(code, 1);
    bytes[3] = get_continuation_byte(code, 0);
    length = 4;
  }
  if(*count + length > capacity - 1) return false;
  memcpy(out + *count, bytes, length);
  *count += length;
  return true;
}

static int32_t join_surrogate_pair(int32_t high, int32_t low) {
  return FIRST_SUPPLEMENTARY_CODE_POINT +
         ((high - HIGH_SURROGATE_FIRST) << BITS_PER_SURROGATE_HALF) +
         (low - LOW_SURROGATE_FIRST);
}

static int32_t read_unicode_escape(reader* r) {
  int32_t first = read_hex4(r);
  if(first < 0) return -1;
  if(first >= LOW_SURROGATE_FIRST && first <= LOW_SURROGATE_LAST) return -1;
  if(first < HIGH_SURROGATE_FIRST || first > HIGH_SURROGATE_LAST) return first;
  if(r->past_end - r->next_byte < 2 ||
     r->next_byte[0] != '\\' ||
     r->next_byte[1] != 'u')
    return -1;
  r->next_byte += 2;
  int32_t second = read_hex4(r);
  if(second < LOW_SURROGATE_FIRST || second > LOW_SURROGATE_LAST) return -1;
  return join_surrogate_pair(first, second);
}

static int32_t get_escaped_byte(uint8_t letter) {
  switch(letter) {
    case '"':
      return '"';
    case '\\':
      return '\\';
    case '/':
      return '/';
    case 'b':
      return '\b';
    case 'f':
      return '\f';
    case 'n':
      return '\n';
    case 'r':
      return '\r';
    case 't':
      return '\t';
  }
  return -1;
}

static string_read read_string(reader* r, char* out, uint32_t capacity) {
  if(skip_space_and_take(r, '"') == false) return STRING_BAD;
  uint32_t count = 0;
  bool is_too_long = false;
  while(true) {
    if(r->next_byte >= r->past_end) return STRING_BAD;
    uint8_t byte = *r->next_byte;
    r->next_byte++;
    if(byte == '"') break;
    if(byte < FIRST_PRINTABLE) return STRING_BAD;
    if(byte == '\\') {
      if(r->next_byte >= r->past_end) return STRING_BAD;
      uint8_t letter = *r->next_byte;
      r->next_byte++;
      int32_t value = -1;
      if(letter == 'u') {
        value = read_unicode_escape(r);
      } else {
        value = get_escaped_byte(letter);
      }
      if(value <= 0) return STRING_BAD;
      if(is_too_long == false &&
         append_utf8(out, capacity, &count, (uint32_t)value) == false)
        is_too_long = true;
      continue;
    }
    if(count + 1 > capacity - 1) is_too_long = true;
    if(is_too_long) continue;
    out[count] = (char)byte;
    count++;
  }
  if(is_too_long) return STRING_TOO_LONG;
  out[count] = 0;
  if(is_well_formed_utf8(out, count) == false) return STRING_BAD;
  return STRING_READ;
}

static join_key classify_key(const char* key) {
  if(strcmp(key, "ssid") == 0) return KEY_SSID;
  if(strcmp(key, "psk") == 0) return KEY_PSK;
  if(strcmp(key, "name") == 0) return KEY_NAME;
  return KEY_UNKNOWN;
}

static bool has_no_control_character(const char* text) {
  for(const char* at = text; *at != 0; at++) {
    uint8_t byte = *at;
    if(byte < FIRST_PRINTABLE || byte == DELETE_CHARACTER) return false;
  }
  return true;
}

static const char bad_json[] =
  "bad JSON: {\"ssid\":..,\"psk\":..[,\"name\":..]}";
#define OVER_THE_LIMIT                                                       \
  "over the limit of 32; accented letters, other alphabets and emoji count " \
  "as 2 or more"
static const char ssid_too_long[] = "ssid: " OVER_THE_LIMIT;
static const char bad_psk[] =
  "psk: 8 to 63 printable ASCII characters, or empty for an open network";
static const char name_too_long[] = "name: " OVER_THE_LIMIT;

static const char* read_join_value_or_refusal(reader* r, join_key key,
                                              sc_config_network* network,
                                              char* name) {
  string_read result = STRING_BAD;
  const char* too_long = bad_json;
  switch(key) {
    case KEY_SSID:
      result = read_string(r, network->ssid, sizeof network->ssid);
      too_long = ssid_too_long;
      break;
    case KEY_PSK:
      result = read_string(r, network->psk, sizeof network->psk);
      too_long = bad_psk;
      break;
    case KEY_NAME:
      result = read_string(r, name, SC_CONFIG_NAME_MAX_BYTES + 1);
      too_long = name_too_long;
      break;
    case KEY_UNKNOWN:
      return "unknown key: ssid, psk and name only";
  }
  switch(result) {
    case STRING_READ:
      return NULL;
    case STRING_TOO_LONG:
      return too_long;
    case STRING_BAD:
      return bad_json;
  }
  return bad_json;
}

static const char* parse_join_or_refusal(const char* body, uint32_t length,
                                         sc_config_network* network,
                                         char* name) {
  memset(network, 0, sizeof *network);
  name[0] = 0;
  if(body == NULL) return bad_json;
  reader r = {body, body + length};
  bool is_seen[KEY_UNKNOWN] = {false, false, false};
  if(skip_space_and_take(&r, '{') == false) return bad_json;
  bool is_closed = skip_space_and_take(&r, '}');
  while(is_closed == false) {
    char key_text[JOIN_KEY_MAX_WITH_NUL];
    join_key key = KEY_UNKNOWN;
    switch(read_string(&r, key_text, sizeof key_text)) {
      case STRING_READ:
        key = classify_key(key_text);
        break;
      case STRING_TOO_LONG:
        break;
      case STRING_BAD:
        return bad_json;
    }
    if(skip_space_and_take(&r, ':') == false) return bad_json;
    if(key != KEY_UNKNOWN && is_seen[key]) return "repeated key";
    const char* refusal = read_join_value_or_refusal(&r, key, network, name);
    if(refusal != NULL) return refusal;
    is_seen[key] = true;
    if(skip_space_and_take(&r, ',')) continue;
    if(skip_space_and_take(&r, '}') == false) return bad_json;
    is_closed = true;
  }
  skip_space(&r);
  if(r.next_byte != r.past_end) return bad_json;
  if(is_seen[KEY_SSID] == false) return "ssid missing";
  if(is_seen[KEY_PSK] == false) return "psk missing (\"\" for an open network)";
  if(network->ssid[0] == 0) return "ssid: empty";
  if(sc_config_is_psk_valid(network->psk) == false) return bad_psk;
  if(has_no_control_character(name) == false)
    return "name: no control characters";
  return NULL;
}

typedef enum route {
  ROUTE_ROOT,
  ROUTE_PAGE,
  ROUTE_SCAN,
  ROUTE_JOIN,
  ROUTE_STATUS,
  ROUTE_DONE,
  ROUTE_UNKNOWN
} route;

typedef enum request_method {
  METHOD_GET,
  METHOD_POST,
  METHOD_OTHER
} request_method;

static bool is_path_with_optional_query(const char* path, const char* name) {
  size_t length = strlen(name);
  if(strncmp(path, name, length) != 0) return false;
  return path[length] == 0 || path[length] == '?';
}

static route classify_route(const char* path) {
  if(path == NULL) return ROUTE_UNKNOWN;
  if(is_path_with_optional_query(path, "/")) return ROUTE_ROOT;
  if(is_path_with_optional_query(path, "/setup")) return ROUTE_PAGE;
  if(is_path_with_optional_query(path, "/setup/scan")) return ROUTE_SCAN;
  if(is_path_with_optional_query(path, "/setup/join")) return ROUTE_JOIN;
  if(is_path_with_optional_query(path, "/setup/status")) return ROUTE_STATUS;
  if(is_path_with_optional_query(path, "/setup/done")) return ROUTE_DONE;
  return ROUTE_UNKNOWN;
}

static request_method classify_method(const char* name) {
  if(name == NULL) return METHOD_OTHER;
  if(strcmp(name, "GET") == 0) return METHOD_GET;
  if(strcmp(name, "POST") == 0) return METHOD_POST;
  return METHOD_OTHER;
}

static bool is_ap_host(const char* host) {
  if(host == NULL) return false;
  return strcmp(host, SC_SETUP_AP_ADDRESS) == 0 ||
         strcmp(host, AP_HOST_WITH_PORT) == 0;
}

static void reply_json(sc_setup* setup, sc_setup_reply* reply, uint16_t status,
                       const writer* w) {
  reply->status = status;
  reply->content_type = JSON_TYPE;
  reply->body = setup->last_reply_json;
  reply->body_length = w->length;
}

static void reply_error(sc_setup* setup, sc_setup_reply* reply, uint16_t status,
                        const char* message) {
  writer w =
    start_writer(setup->last_reply_json, sizeof setup->last_reply_json);
  put_text(&w, "{\"error\":");
  put_json_string(&w, message);
  put_character(&w, '}');
  reply_json(setup, reply, status, &w);
}

static void reply_redirect(sc_setup_reply* reply) {
  reply->status = 302;
  reply->content_type = TEXT_TYPE;
  reply->body = NULL;
  reply->body_length = 0;
  reply->location = PORTAL_URL;
}

static void reply_page(sc_setup_reply* reply) {
  reply->status = 200;
  reply->content_type = HTML_TYPE;
  reply->body = sc_portal_page_gzip;
  reply->body_length = sc_portal_page_gzip_bytes;
  reply->content_encoding = "gzip";
}

static bool is_same_ssid(const sc_setup_network* a, const sc_setup_network* b) {
  return strcmp(a->ssid, b->ssid) == 0;
}

static void sort_strongest_first_keeping_scan_order(sc_setup_network* scan,
                                                    uint32_t kept) {
  for(uint32_t i = 1; i < kept; i++) {
    sc_setup_network moving = scan[i];
    uint32_t k = i;
    while(k > 0 && scan[k - 1].rssi_dbm < moving.rssi_dbm) {
      scan[k] = scan[k - 1];
      k--;
    }
    scan[k] = moving;
  }
}

static uint32_t thin_scan_strongest_first(sc_setup_network* scan,
                                          uint32_t count) {
  uint32_t kept = 0;
  for(uint32_t i = 0; i < count; i++) {
    sc_setup_network candidate = scan[i];
    candidate.ssid[SC_CONFIG_SSID_MAX] = 0;
    if(candidate.ssid[0] == 0) continue;
    if(is_well_formed_utf8(candidate.ssid, (uint32_t)strlen(candidate.ssid)) ==
       false)
      continue;
    bool is_duplicate = false;
    for(uint32_t k = 0; k < kept; k++) {
      if(is_same_ssid(&scan[k], &candidate) == false) continue;
      is_duplicate = true;
      if(candidate.rssi_dbm > scan[k].rssi_dbm) scan[k] = candidate;
    }
    if(is_duplicate) continue;
    scan[kept] = candidate;
    kept++;
  }
  sort_strongest_first_keeping_scan_order(scan, kept);
  return kept;
}

static void answer_scan_list(sc_setup* setup, sc_setup_reply* reply) {
  const sc_setup_radio* radio = setup->radio;
  bool is_busy = false;
  int32_t count = radio->scan_results(radio->ctx, setup->scan_scratch,
                                      SC_SETUP_SCAN_MAX, &is_busy);
  if(count < 0) {
    reply_error(setup, reply, 503, "radio busy");
    return;
  }
  uint32_t count_within_scratch = (uint32_t)count;
  if(count_within_scratch > SC_SETUP_SCAN_MAX)
    count_within_scratch = SC_SETUP_SCAN_MAX;
  uint32_t kept =
    thin_scan_strongest_first(setup->scan_scratch, count_within_scratch);

  writer w =
    start_writer(setup->last_reply_json, sizeof setup->last_reply_json);
  put_text(&w, "{\"busy\":");
  put_text(&w, is_busy ? "true" : "false");
  put_text(&w, ",\"networks\":[");
  w.capacity -= CLOSING_BRACKETS_BYTES;
  for(uint32_t i = 0; i < kept; i++) {
    uint32_t entry_start = w.length;
    if(i > 0) put_character(&w, ',');
    put_text(&w, "{\"ssid\":");
    put_json_string(&w, setup->scan_scratch[i].ssid);
    put_text(&w, ",\"rssi\":");
    put_decimal(&w, setup->scan_scratch[i].rssi_dbm);
    put_text(&w, ",\"auth\":");
    put_json_string(&w, get_auth_word(setup->scan_scratch[i].auth));
    put_character(&w, '}');
    if(w.is_full) {
      w.length = entry_start;
      break;
    }
  }
  w.capacity += CLOSING_BRACKETS_BYTES;
  w.is_full = false;
  put_text(&w, "]}");
  reply_json(setup, reply, 200, &w);
}

static void answer_scan_start(sc_setup* setup, sc_setup_reply* reply) {
  const sc_setup_radio* radio = setup->radio;
  if(radio->scan_start(radio->ctx) != 0) {
    reply_error(setup, reply, 503, "radio busy");
    return;
  }
  writer w =
    start_writer(setup->last_reply_json, sizeof setup->last_reply_json);
  put_text(&w, "{\"busy\":true}");
  reply_json(setup, reply, 202, &w);
}

static void answer_join(sc_setup* setup, const char* body, uint32_t length,
                        sc_setup_reply* reply) {
  if(setup->state == SC_SETUP_DONE) {
    reply_error(setup, reply, 409, "setup is done");
    return;
  }
  if(length > SC_SETUP_BODY_MAX) {
    reply_error(setup, reply, 400, SC_SETUP_BODY_TOO_LONG_MESSAGE);
    return;
  }
  sc_config_network network;
  char name[SC_CONFIG_NAME_MAX_BYTES + 1];
  const char* refusal = parse_join_or_refusal(body, length, &network, name);
  if(refusal != NULL) {
    reply_error(setup, reply, 400, refusal);
    return;
  }
  const sc_setup_radio* radio = setup->radio;
  if(radio->join_start(radio->ctx, network.ssid, network.psk) != 0) {
    reply_error(setup, reply, 503, "radio busy");
    return;
  }
  setup->last_join_network = network;
  memcpy(setup->posted_name_or_empty_to_keep, name,
         sizeof setup->posted_name_or_empty_to_keep);
  setup->state = SC_SETUP_JOINING;
  setup->last_join_failure = SC_SETUP_REASON_NONE;
  memset(setup->joined_ipv4, 0, sizeof setup->joined_ipv4);
  setup->is_join_clock_started = false;
  writer w =
    start_writer(setup->last_reply_json, sizeof setup->last_reply_json);
  put_text(&w, "{\"state\":\"joining\"}");
  reply_json(setup, reply, 202, &w);
}

static bool has_lan_address(const sc_setup* setup) {
  return setup->state == SC_SETUP_CONNECTED || setup->state == SC_SETUP_DONE;
}

static void put_fingerprint_or_null(writer* w, const sc_setup_device* device) {
  if(device->certificate_sha256_hex_or_empty[0] == 0) {
    put_text(w, "null");
    return;
  }
  put_json_string(w, device->certificate_sha256_hex_or_empty);
}

static void answer_status(sc_setup* setup, sc_setup_reply* reply) {
  const sc_setup_device* device = setup->device;
  writer w =
    start_writer(setup->last_reply_json, sizeof setup->last_reply_json);
  put_text(&w, "{\"state\":");
  put_json_string(&w, get_state_word(setup->state));
  put_text(&w, ",\"reason\":");
  if(setup->last_join_failure == SC_SETUP_REASON_NONE) {
    put_text(&w, "null");
  } else {
    put_json_string(&w, get_reason_word(setup->last_join_failure));
  }
  put_text(&w, ",\"ip\":");
  if(has_lan_address(setup)) {
    put_character(&w, '"');
    put_dotted_address(&w, setup->joined_ipv4);
    put_character(&w, '"');
  } else {
    put_text(&w, "null");
  }
  put_text(&w, ",\"device\":");
  put_json_string(&w, device->ap_ssid);
  put_text(&w, ",\"kind\":");
  put_json_string(&w, get_kind_word(device->kind));
  put_text(&w, ",\"url\":");
  if(has_lan_address(setup)) {
    put_quoted_https_url(&w, setup->joined_ipv4);
  } else {
    put_text(&w, "null");
  }
  put_text(&w, ",\"fingerprint\":");
  put_fingerprint_or_null(&w, device);
  put_character(&w, '}');
  reply_json(setup, reply, 200, &w);
}

static void answer_done(sc_setup* setup, sc_setup_reply* reply) {
  switch(setup->state) {
    case SC_SETUP_DONE:
      reply->status = 200;
      reply->content_type = JSON_TYPE;
      reply->body = setup->first_done_reply;
      reply->body_length = setup->first_done_reply_length;
      return;
    case SC_SETUP_CONNECTED:
      break;
    case SC_SETUP_IDLE:
    case SC_SETUP_JOINING:
    case SC_SETUP_FAILED:
      reply_error(setup, reply, 409, "not connected");
      return;
  }
  sc_config* config =
    &setup->config_built_off_the_stack_so_a_failed_save_keeps_the_old;
  *config = setup->saved_config;
  if(sc_config_add_network(config, setup->last_join_network.ssid,
                           setup->last_join_network.psk) != 0) {
    reply_error(setup, reply, 500, "bad network");
    return;
  }
  if(setup->posted_name_or_empty_to_keep[0] != 0)
    memcpy(config->name, setup->posted_name_or_empty_to_keep,
           sizeof config->name);
  const sc_setup_radio* radio = setup->radio;
  if(radio->fill_random(radio->ctx, config->pairing_secret,
                        sizeof config->pairing_secret) != 0) {
    reply_error(setup, reply, 500, "no random numbers");
    return;
  }
  if(sc_config_save(setup->flash, config) != 0) {
    reply_error(setup, reply, 500, "flash write failed");
    return;
  }
  setup->saved_config = *config;
  setup->has_saved_config = true;
  setup->state = SC_SETUP_DONE;
  setup->is_close_clock_started = false;

  writer w =
    start_writer(setup->first_done_reply, sizeof setup->first_done_reply);
  put_text(&w, "{\"url\":");
  put_quoted_https_url(&w, setup->joined_ipv4);
  put_text(&w, ",\"fingerprint\":");
  put_fingerprint_or_null(&w, setup->device);
  put_text(&w, ",\"pairing\":\"");
  for(uint32_t i = 0; i < sizeof config->pairing_secret; i++)
    put_hex_byte(&w, config->pairing_secret[i]);
  put_text(&w, "\"}");
  setup->first_done_reply_length = w.length;
  reply->status = 200;
  reply->content_type = JSON_TYPE;
  reply->body = setup->first_done_reply;
  reply->body_length = setup->first_done_reply_length;
}

int32_t sc_setup_init(sc_setup* setup, const sc_flash* flash,
                      const sc_setup_radio* radio,
                      const sc_setup_device* device) {
  if(setup == NULL || flash == NULL || radio == NULL || device == NULL)
    return -1;
  if(radio->scan_start == NULL ||
     radio->scan_results == NULL ||
     radio->join_start == NULL ||
     radio->join_poll == NULL ||
     radio->ap_close == NULL ||
     radio->fill_random == NULL)
    return -1;
  sc_record record = {flash, SC_CONFIG_OFFSET, SC_CONFIG_COPY_BYTES};
  if(sc_record_fits(&record) == false) return -1;
  memset(setup, 0, sizeof *setup);
  setup->flash = flash;
  setup->radio = radio;
  setup->device = device;
  setup->state = SC_SETUP_IDLE;
  setup->last_join_failure = SC_SETUP_REASON_NONE;
  setup->has_saved_config =
    sc_config_load(flash, &setup->saved_config) == SC_CONFIG_FOUND;
  return 0;
}

static void start_reply(sc_setup_reply* reply) {
  reply->status = 500;
  reply->content_type = TEXT_TYPE;
  reply->body = NULL;
  reply->body_length = 0;
  reply->content_encoding = NULL;
  reply->location = NULL;
}

void sc_setup_handle(sc_setup* setup, const char* method, const char* host,
                     const char* path, const char* body, uint32_t body_length,
                     sc_setup_reply* reply) {
  start_reply(reply);
  if(is_ap_host(host) == false) {
    reply_redirect(reply);
    return;
  }
  request_method asked = classify_method(method);
  switch(classify_route(path)) {
    case ROUTE_ROOT:
      if(asked == METHOD_GET) {
        reply_redirect(reply);
        return;
      }
      break;
    case ROUTE_PAGE:
      if(asked == METHOD_GET) {
        reply_page(reply);
        return;
      }
      break;
    case ROUTE_SCAN:
      if(asked == METHOD_GET) {
        answer_scan_list(setup, reply);
        return;
      }
      if(asked == METHOD_POST) {
        answer_scan_start(setup, reply);
        return;
      }
      break;
    case ROUTE_JOIN:
      if(asked == METHOD_POST) {
        answer_join(setup, body, body_length, reply);
        return;
      }
      break;
    case ROUTE_STATUS:
      if(asked == METHOD_GET) {
        answer_status(setup, reply);
        return;
      }
      break;
    case ROUTE_DONE:
      if(asked == METHOD_POST) {
        answer_done(setup, reply);
        return;
      }
      break;
    case ROUTE_UNKNOWN:
      reply_error(setup, reply, 404, "not found");
      return;
  }
  reply_error(setup, reply, 405, "method not allowed");
}

static void reply_constant_json(sc_setup_reply* reply, uint16_t status,
                                const char* json, size_t length) {
  reply->status = status;
  reply->content_type = JSON_TYPE;
  reply->body = (const uint8_t*)json;
  reply->body_length = (uint32_t)length;
}

static const char managed_status[] = "{\"state\":\"managed\"}";
static const char managed_refusal[] =
  "{\"error\":\"" SC_SETUP_MANAGED_BY_THE_SYSTEM_MESSAGE "\"}";
static const char managed_not_found[] = "{\"error\":\"not found\"}";
static const char managed_wrong_method[] = "{\"error\":\"method not allowed\"}";

void sc_setup_handle_managed_by_the_system(const char* method, const char* path,
                                           sc_setup_reply* reply) {
  start_reply(reply);
  bool is_get = classify_method(method) == METHOD_GET;
  switch(classify_route(path)) {
    case ROUTE_PAGE:
      if(is_get) {
        reply_page(reply);
        return;
      }
      break;
    case ROUTE_STATUS:
      if(is_get) {
        reply_constant_json(reply, 200, managed_status,
                            sizeof managed_status - 1);
        return;
      }
      break;
    case ROUTE_SCAN:
    case ROUTE_JOIN:
    case ROUTE_DONE:
      reply_constant_json(reply, 409, managed_refusal,
                          sizeof managed_refusal - 1);
      return;
    case ROUTE_ROOT:
    case ROUTE_UNKNOWN:
      reply_constant_json(reply, 404, managed_not_found,
                          sizeof managed_not_found - 1);
      return;
  }
  reply_constant_json(reply, 405, managed_wrong_method,
                      sizeof managed_wrong_method - 1);
}

static void poll_join(sc_setup* setup, uint32_t now_ms) {
  if(setup->is_join_clock_started == false) {
    setup->is_join_clock_started = true;
    setup->join_clock_start_ms = now_ms;
  }
  const sc_setup_radio* radio = setup->radio;
  sc_setup_reason reason = SC_SETUP_REASON_OTHER;
  uint8_t ipv4[4] = {0, 0, 0, 0};
  switch(radio->join_poll(radio->ctx, &reason, ipv4)) {
    case SC_SETUP_JOIN_BUSY:
      if(now_ms - setup->join_clock_start_ms >= SC_SETUP_JOIN_TIMEOUT_MS) {
        setup->state = SC_SETUP_FAILED;
        setup->last_join_failure = SC_SETUP_REASON_TIMEOUT;
      }
      break;
    case SC_SETUP_JOIN_CONNECTED:
      setup->state = SC_SETUP_CONNECTED;
      memcpy(setup->joined_ipv4, ipv4, sizeof setup->joined_ipv4);
      break;
    case SC_SETUP_JOIN_FAILED:
      setup->state = SC_SETUP_FAILED;
      setup->last_join_failure = reason;
      if(reason == SC_SETUP_REASON_NONE)
        setup->last_join_failure = SC_SETUP_REASON_OTHER;
      break;
  }
}

static void poll_link_lost(sc_setup* setup) {
  const sc_setup_radio* radio = setup->radio;
  sc_setup_reason reason = SC_SETUP_REASON_OTHER;
  uint8_t ipv4[4] = {0, 0, 0, 0};
  switch(radio->join_poll(radio->ctx, &reason, ipv4)) {
    case SC_SETUP_JOIN_BUSY:
      break;
    case SC_SETUP_JOIN_CONNECTED:
      memcpy(setup->joined_ipv4, ipv4, sizeof setup->joined_ipv4);
      break;
    case SC_SETUP_JOIN_FAILED:
      setup->state = SC_SETUP_FAILED;
      setup->last_join_failure = reason;
      if(reason == SC_SETUP_REASON_NONE)
        setup->last_join_failure = SC_SETUP_REASON_OTHER;
      memset(setup->joined_ipv4, 0, sizeof setup->joined_ipv4);
      break;
  }
}

static void poll_close(sc_setup* setup, uint32_t now_ms) {
  if(setup->is_ap_closed) return;
  if(setup->is_close_clock_started == false) {
    setup->is_close_clock_started = true;
    setup->close_clock_start_ms = now_ms;
    return;
  }
  if(now_ms - setup->close_clock_start_ms < SC_SETUP_CLOSE_AFTER_MS) return;
  setup->radio->ap_close(setup->radio->ctx);
  setup->is_ap_closed = true;
}

void sc_setup_poll(sc_setup* setup, uint32_t now_ms) {
  switch(setup->state) {
    case SC_SETUP_IDLE:
    case SC_SETUP_FAILED:
      break;
    case SC_SETUP_JOINING:
      poll_join(setup, now_ms);
      break;
    case SC_SETUP_CONNECTED:
      poll_link_lost(setup);
      break;
    case SC_SETUP_DONE:
      poll_close(setup, now_ms);
      break;
  }
}

bool sc_setup_has_network(const sc_setup* setup) {
  return setup->has_saved_config && setup->saved_config.network_count > 0;
}

const sc_config* sc_setup_saved_config(const sc_setup* setup) {
  if(setup->has_saved_config == false) return NULL;
  return &setup->saved_config;
}

bool sc_setup_is_ap_closed(const sc_setup* setup) {
  return setup->is_ap_closed;
}
