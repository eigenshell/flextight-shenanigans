/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_setup.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sc_config.h"
#include "sc_portal.h"
#include "sc_record.h"

/* where every captive probe and "/" is sent */
#define PORTAL_URL "http://" SC_SETUP_AP_ADDRESS "/setup"
/* the AP's address with the default port, as some clients send it */
#define AP_HOST_WITH_PORT SC_SETUP_AP_ADDRESS ":80"
#define JSON_TYPE "application/json"
#define HTML_TYPE "text/html; charset=utf-8"
#define TEXT_TYPE "text/plain"
/* a join body's key at its longest ("ssid", "psk", "name"), NUL
 * included: a longer one is unknown anyway */
#define KEY_MAX 8
/* ASCII control characters: below space, and DEL */
#define FIRST_PRINTABLE 0x20
#define DELETE_CHARACTER 0x7F
/* the UTF-16 surrogates a \uXXXX escape may carry, in two halves */
#define HIGH_SURROGATE_FIRST 0xD800
#define HIGH_SURROGATE_LAST 0xDBFF
#define LOW_SURROGATE_FIRST 0xDC00
#define LOW_SURROGATE_LAST 0xDFFF
/* the last Unicode code point */
#define LAST_CODE_POINT 0x10FFFF

static const char hex_digits[] = "0123456789abcdef";

/* ---- writing JSON ------------------------------------------------- */

/* Text going into a fixed buffer. Once something does not fit, nothing
 * more is added and is_full says so. */
typedef struct writer {
  /* the next byte, and one past the last usable one */
  char* at;
  char* end;
  /* something did not fit */
  bool is_full;
} writer;

static writer start_writer(char* buffer, uint32_t capacity) {
  writer w = {buffer, buffer + capacity, false};
  return w;
}

static void put_bytes(writer* w, const char* bytes, uint32_t length) {
  if(w->is_full) return;
  /* safe: at never passes end, so the difference is not negative */
  if((uint32_t)(w->end - w->at) < length) {
    w->is_full = true;
    return;
  }
  memcpy(w->at, bytes, length);
  w->at += length;
}

static void put_character(writer* w, char character) {
  put_bytes(w, &character, 1);
}

static void put_text(writer* w, const char* text) {
  /* safe: every text here is far shorter than 4 GiB */
  put_bytes(w, text, (uint32_t)strlen(text));
}

static void put_decimal(writer* w, int32_t value) {
  char digits[12];
  uint32_t count = 0;
  /* the size as unsigned: -2147483648 has no positive int32_t, but
   * 0 - its unsigned form is 2147483648 exactly */
  uint32_t magnitude = (uint32_t)value;
  if(value < 0) magnitude = 0u - magnitude;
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

/* one byte as two lower-case hex digits: the top 4 bits (>> 4), then
 * the bottom 4 (& 0x0F) */
static void put_hex_byte(writer* w, uint8_t byte) {
  put_character(w, hex_digits[byte >> 4]);
  put_character(w, hex_digits[byte & 0x0F]);
}

/* text as a JSON string with its quotes: '"' and '\\' escaped, control
 * characters as \u00XX; every other byte as it is (UTF-8 passes) */
static void put_string(writer* w, const char* text) {
  put_character(w, '"');
  for(const char* at = text; *at != 0; at++) {
    /* safe: char to uint8_t keeps the byte as it is */
    uint8_t byte = (uint8_t)*at;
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

/* "a.b.c.d" (no quotes) */
static void put_address(writer* w, const uint8_t ipv4[4]) {
  for(uint32_t i = 0; i < 4; i++) {
    if(i > 0) put_character(w, '.');
    put_decimal(w, ipv4[i]);
  }
}

/* the main page's address, "https://a.b.c.d/", with its quotes */
static void put_url(writer* w, const uint8_t ipv4[4]) {
  put_text(w, "\"https://");
  put_address(w, ipv4);
  put_text(w, "/\"");
}

/* ---- the words the JSON uses -------------------------------------- */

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

/* ---- UTF-8 -------------------------------------------------------- */

/* How many bytes a UTF-8 sequence starting with lead has: 1 to 4; 0
 * when lead cannot start one. The top bits tell: 0xxxxxxx is one
 * byte, 110xxxxx two, 1110xxxx three, 11110xxx four. */
static uint32_t get_sequence_length(uint8_t lead) {
  if(lead < 0x80) return 1;
  if((lead & 0xE0) == 0xC0) return 2;
  if((lead & 0xF0) == 0xE0) return 3;
  if((lead & 0xF8) == 0xF0) return 4;
  return 0;
}

/* true when bytes are well-formed UTF-8 (RFC 3629): every sequence
 * complete, in its shortest form, no surrogates, nothing past
 * U+10FFFF */
static bool is_utf8(const uint8_t* bytes, uint32_t length) {
  /* per sequence length: the lead byte's value bits, and the smallest
   * code point that needs that many bytes */
  static const uint8_t lead_mask[5] = {0, 0x7F, 0x1F, 0x0F, 0x07};
  static const uint32_t smallest[5] = {0, 0, 0x80, 0x800, 0x10000};
  uint32_t i = 0;
  while(i < length) {
    uint32_t sequence = get_sequence_length(bytes[i]);
    if(sequence == 0 || length - i < sequence) return false;
    uint32_t code = bytes[i] & lead_mask[sequence];
    for(uint32_t k = 1; k < sequence; k++) {
      /* each following byte is 10xxxxxx: 6 more bits of the code */
      if((bytes[i + k] & 0xC0) != 0x80) return false;
      code = (code << 6) | (bytes[i + k] & 0x3F);
    }
    if(sequence > 1 && code < smallest[sequence]) return false;
    if(code > LAST_CODE_POINT) return false;
    if(code >= HIGH_SURROGATE_FIRST && code <= LOW_SURROGATE_LAST) return false;
    i += sequence;
  }
  return true;
}

/* ---- reading the join body ---------------------------------------- */

/* The request body being read. */
typedef struct reader {
  /* the next byte, and one past the last */
  const uint8_t* at;
  const uint8_t* end;
} reader;

/* How reading one string went. */
typedef enum string_read {
  /* read, decoded and NUL-terminated */
  STRING_READ,
  /* longer than the buffer */
  STRING_TOO_LONG,
  /* not a JSON string, a NUL in it, or not UTF-8 */
  STRING_BAD
} string_read;

/* The join body's keys. */
typedef enum join_key { KEY_SSID, KEY_PSK, KEY_NAME, KEY_UNKNOWN } join_key;

static void skip_space(reader* r) {
  while(r->at < r->end &&
        (*r->at == ' ' || *r->at == '\t' || *r->at == '\n' || *r->at == '\r'))
    r->at++;
}

/* true (and past it) when the next byte after any space is c */
static bool take(reader* r, uint8_t c) {
  skip_space(r);
  if(r->at < r->end && *r->at == c) {
    r->at++;
    return true;
  }
  return false;
}

/* The value of one hex digit, or -1 when c is none. */
static int32_t get_hex_value(uint8_t c) {
  if(c >= '0' && c <= '9') return c - '0';
  if(c >= 'a' && c <= 'f') return c - 'a' + 10;
  if(c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

/* Four hex digits after "\u" as a number, or -1. */
static int32_t read_hex4(reader* r) {
  if(r->end - r->at < 4) return -1;
  int32_t value = 0;
  for(uint32_t i = 0; i < 4; i++) {
    int32_t digit = get_hex_value(r->at[i]);
    if(digit < 0) return -1;
    /* each digit is 4 more bits: shift the rest up to make room */
    value = (value << 4) | digit;
  }
  r->at += 4;
  return value;
}

/* Adds code point code to out as UTF-8 (1 to 4 bytes). false when it
 * does not fit before the NUL's place. */
static bool put_utf8(char* out, uint32_t capacity, uint32_t* count,
                     uint32_t code) {
  uint8_t bytes[4];
  uint32_t length = 0;
  /* the code's bits spread over the bytes: the lead byte's top bits say
   * how many follow (110, 1110, 11110), each next byte starts with 10 */
  if(code < 0x80) {
    bytes[0] = (uint8_t)code;
    length = 1;
  } else if(code < 0x800) {
    bytes[0] = (uint8_t)(0xC0 | (code >> 6));
    bytes[1] = (uint8_t)(0x80 | (code & 0x3F));
    length = 2;
  } else if(code < 0x10000) {
    bytes[0] = (uint8_t)(0xE0 | (code >> 12));
    bytes[1] = (uint8_t)(0x80 | ((code >> 6) & 0x3F));
    bytes[2] = (uint8_t)(0x80 | (code & 0x3F));
    length = 3;
  } else {
    bytes[0] = (uint8_t)(0xF0 | (code >> 18));
    bytes[1] = (uint8_t)(0x80 | ((code >> 12) & 0x3F));
    bytes[2] = (uint8_t)(0x80 | ((code >> 6) & 0x3F));
    bytes[3] = (uint8_t)(0x80 | (code & 0x3F));
    length = 4;
  }
  if(*count + length > capacity - 1) return false;
  memcpy(out + *count, bytes, length);
  *count += length;
  return true;
}

/* The code point a "\u" escape carries (the "\u" read already),
 * joining a surrogate pair into one; -1 when malformed. */
static int32_t read_unicode_escape(reader* r) {
  int32_t first = read_hex4(r);
  if(first < 0) return -1;
  if(first >= LOW_SURROGATE_FIRST && first <= LOW_SURROGATE_LAST) return -1;
  if(first < HIGH_SURROGATE_FIRST || first > HIGH_SURROGATE_LAST) return first;
  /* a high surrogate: a low one must follow as "\uDC00".."\uDFFF" */
  if(r->end - r->at < 2 || r->at[0] != '\\' || r->at[1] != 'u') return -1;
  r->at += 2;
  int32_t second = read_hex4(r);
  if(second < LOW_SURROGATE_FIRST || second > LOW_SURROGATE_LAST) return -1;
  /* each half carries 10 bits of (code - 0x10000) */
  return 0x10000 +
         ((first - HIGH_SURROGATE_FIRST) << 10) +
         (second - LOW_SURROGATE_FIRST);
}

/* The byte a one-letter escape stands for ("\n" -> newline), or -1. */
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

/* Reads a JSON string into out (capacity bytes, NUL included), its
 * escapes decoded to UTF-8. No NUL may be in it (it becomes a C
 * string), and the whole must be UTF-8. A string too long for out is
 * still read to its closing quote (the reader stands after it). */
static string_read read_string(reader* r, char* out, uint32_t capacity) {
  if(take(r, '"') == false) return STRING_BAD;
  uint32_t count = 0;
  bool is_too_long = false;
  while(true) {
    if(r->at >= r->end) return STRING_BAD;
    uint8_t byte = *r->at;
    r->at++;
    if(byte == '"') break;
    /* JSON allows no raw control character inside a string */
    if(byte < FIRST_PRINTABLE) return STRING_BAD;
    if(byte == '\\') {
      if(r->at >= r->end) return STRING_BAD;
      uint8_t letter = *r->at;
      r->at++;
      int32_t value = -1;
      if(letter == 'u') {
        value = read_unicode_escape(r);
      } else {
        value = get_escaped_byte(letter);
      }
      if(value <= 0) return STRING_BAD;
      /* safe: value is positive here */
      if(is_too_long == false &&
         put_utf8(out, capacity, &count, (uint32_t)value) == false)
        is_too_long = true;
      continue;
    }
    /* a raw byte (UTF-8 is checked as a whole at the end) */
    if(count + 1 > capacity - 1) is_too_long = true;
    if(is_too_long) continue;
    out[count] = (char)byte;
    count++;
  }
  if(is_too_long) return STRING_TOO_LONG;
  out[count] = 0;
  /* safe: char to uint8_t keeps the byte as it is */
  if(is_utf8((const uint8_t*)out, count) == false) return STRING_BAD;
  return STRING_READ;
}

static join_key classify_key(const char* key) {
  if(strcmp(key, "ssid") == 0) return KEY_SSID;
  if(strcmp(key, "psk") == 0) return KEY_PSK;
  if(strcmp(key, "name") == 0) return KEY_NAME;
  return KEY_UNKNOWN;
}

/* true when text holds no control character */
static bool has_no_control(const char* text) {
  for(const char* at = text; *at != 0; at++) {
    /* safe: char to uint8_t keeps the byte as it is */
    uint8_t byte = (uint8_t)*at;
    if(byte < FIRST_PRINTABLE || byte == DELETE_CHARACTER) return false;
  }
  return true;
}

/* the 400 answers' texts */
static const char bad_json[] =
  "bad JSON: {\"ssid\":..,\"psk\":..[,\"name\":..]}";
static const char bad_ssid[] = "ssid: 1 to 32 bytes";
static const char bad_psk[] =
  "psk: 8 to 63 printable ASCII characters, or empty for an open network";
static const char bad_name[] = "name: at most 32 bytes, no control characters";

/* One key's value into the join's fields. NULL, or the refusal. */
static const char* read_join_value(reader* r, join_key key,
                                   sc_config_network* network, char* name) {
  string_read result = STRING_BAD;
  const char* too_long = bad_json;
  switch(key) {
    case KEY_SSID:
      result = read_string(r, network->ssid, sizeof network->ssid);
      too_long = bad_ssid;
      break;
    case KEY_PSK:
      result = read_string(r, network->psk, sizeof network->psk);
      too_long = bad_psk;
      break;
    case KEY_NAME:
      result = read_string(r, name, SC_CONFIG_NAME_MAX + 1);
      too_long = bad_name;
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

/* The join body {"ssid":"..","psk":".."[,"name":".."]}, strictly: an
 * object of strings, no other or repeated key, nothing after it.
 * Returns NULL, or the refusal's text. */
static const char* parse_join(const char* body, uint32_t length,
                              sc_config_network* network, char* name) {
  memset(network, 0, sizeof *network);
  name[0] = 0;
  if(body == NULL) return bad_json;
  /* safe: char to uint8_t keeps the bytes as they are */
  reader r = {(const uint8_t*)body, (const uint8_t*)body + length};
  bool is_seen[KEY_UNKNOWN] = {false, false, false};
  if(take(&r, '{') == false) return bad_json;
  bool is_closed = take(&r, '}');
  while(is_closed == false) {
    char key_text[KEY_MAX];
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
    if(take(&r, ':') == false) return bad_json;
    if(key != KEY_UNKNOWN && is_seen[key]) return "repeated key";
    const char* refusal = read_join_value(&r, key, network, name);
    if(refusal != NULL) return refusal;
    is_seen[key] = true;
    if(take(&r, ',')) continue;
    if(take(&r, '}') == false) return bad_json;
    is_closed = true;
  }
  skip_space(&r);
  if(r.at != r.end) return bad_json;
  if(is_seen[KEY_SSID] == false) return "ssid missing";
  if(is_seen[KEY_PSK] == false) return "psk missing (\"\" for an open network)";
  if(sc_config_is_ssid_valid(network->ssid) == false) return bad_ssid;
  if(sc_config_is_psk_valid(network->psk) == false) return bad_psk;
  if(has_no_control(name) == false) return bad_name;
  return NULL;
}

/* ---- the answers -------------------------------------------------- */

/* The routes the portal knows. */
typedef enum route {
  ROUTE_ROOT,
  ROUTE_PAGE,
  ROUTE_SCAN,
  ROUTE_JOIN,
  ROUTE_STATUS,
  ROUTE_DONE,
  ROUTE_UNKNOWN
} route;

/* The methods it answers. */
typedef enum request_method {
  METHOD_GET,
  METHOD_POST,
  METHOD_OTHER
} request_method;

/* true when path is name, followed by its end or a query */
static bool is_path(const char* path, const char* name) {
  size_t length = strlen(name);
  if(strncmp(path, name, length) != 0) return false;
  return path[length] == 0 || path[length] == '?';
}

static route classify_route(const char* path) {
  if(path == NULL) return ROUTE_UNKNOWN;
  if(is_path(path, "/")) return ROUTE_ROOT;
  if(is_path(path, "/setup")) return ROUTE_PAGE;
  if(is_path(path, "/setup/scan")) return ROUTE_SCAN;
  if(is_path(path, "/setup/join")) return ROUTE_JOIN;
  if(is_path(path, "/setup/status")) return ROUTE_STATUS;
  if(is_path(path, "/setup/done")) return ROUTE_DONE;
  return ROUTE_UNKNOWN;
}

static request_method classify_method(const char* name) {
  if(name == NULL) return METHOD_OTHER;
  if(strcmp(name, "GET") == 0) return METHOD_GET;
  if(strcmp(name, "POST") == 0) return METHOD_POST;
  return METHOD_OTHER;
}

/* true when host names the AP itself (with or without ":80") */
static bool is_ap_host(const char* host) {
  if(host == NULL) return false;
  return strcmp(host, SC_SETUP_AP_ADDRESS) == 0 ||
         strcmp(host, AP_HOST_WITH_PORT) == 0;
}

/* reply as JSON: the writer's text in setup's reply buffer */
static void reply_json(sc_setup* setup, sc_setup_reply* reply, uint16_t status,
                       const writer* w) {
  reply->status = status;
  reply->content_type = JSON_TYPE;
  /* safe: char to uint8_t keeps the bytes as they are */
  reply->body = (const uint8_t*)setup->reply_text;
  /* safe: at is never before the buffer's start */
  reply->body_length = (uint32_t)(w->at - setup->reply_text);
}

/* {"error":"message"} */
static void reply_error(sc_setup* setup, sc_setup_reply* reply, uint16_t status,
                        const char* message) {
  writer w = start_writer(setup->reply_text, sizeof setup->reply_text);
  put_text(&w, "{\"error\":");
  put_string(&w, message);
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
  reply->body = sc_portal_page;
  reply->body_length = sc_portal_page_bytes;
  reply->content_encoding = "gzip";
}

/* true when a and b hold the same SSID */
static bool is_same_ssid(const sc_setup_network* a, const sc_setup_network* b) {
  return strcmp(a->ssid, b->ssid) == 0;
}

/* The raw scan as the page wants it, in place: hidden and non-UTF-8
 * SSIDs left out, one entry per SSID (its strongest), strongest first.
 * Returns how many are left. */
static uint32_t thin_scan(sc_setup_network* scan, uint32_t count) {
  uint32_t kept = 0;
  for(uint32_t i = 0; i < count; i++) {
    sc_setup_network candidate = scan[i];
    /* the radio's string, cut to 32 bytes whatever it wrote */
    candidate.ssid[SC_CONFIG_SSID_MAX] = 0;
    /* safe: char to uint8_t keeps the bytes as they are */
    const uint8_t* bytes = (const uint8_t*)candidate.ssid;
    if(candidate.ssid[0] == 0) continue;
    if(is_utf8(bytes, (uint32_t)strlen(candidate.ssid)) == false) continue;
    bool is_duplicate = false;
    for(uint32_t k = 0; k < kept; k++) {
      if(is_same_ssid(&scan[k], &candidate) == false) continue;
      is_duplicate = true;
      if(candidate.rssi > scan[k].rssi) scan[k] = candidate;
    }
    if(is_duplicate) continue;
    scan[kept] = candidate;
    kept++;
  }
  /* insertion sort, strongest first; equal ones keep the scan's order */
  for(uint32_t i = 1; i < kept; i++) {
    sc_setup_network moving = scan[i];
    uint32_t k = i;
    while(k > 0 && scan[k - 1].rssi < moving.rssi) {
      scan[k] = scan[k - 1];
      k--;
    }
    scan[k] = moving;
  }
  return kept;
}

/* GET /setup/scan */
static void answer_scan_list(sc_setup* setup, sc_setup_reply* reply) {
  const sc_setup_radio* radio = setup->radio;
  bool is_busy = false;
  int32_t count =
    radio->scan_results(radio->ctx, setup->scan, SC_SETUP_SCAN_MAX, &is_busy);
  if(count < 0) {
    reply_error(setup, reply, 503, "radio busy");
    return;
  }
  /* safe: count is not negative here; a radio over capacity is cut */
  uint32_t raw = (uint32_t)count;
  if(raw > SC_SETUP_SCAN_MAX) raw = SC_SETUP_SCAN_MAX;
  uint32_t kept = thin_scan(setup->scan, raw);

  writer w = start_writer(setup->reply_text, sizeof setup->reply_text);
  put_text(&w, "{\"busy\":");
  put_text(&w, is_busy ? "true" : "false");
  put_text(&w, ",\"networks\":[");
  /* keep room for the closing "]}": a list that does not fit ends
   * with the last whole entry (the weakest go) */
  w.end -= 2;
  for(uint32_t i = 0; i < kept; i++) {
    char* entry_start = w.at;
    if(i > 0) put_character(&w, ',');
    put_text(&w, "{\"ssid\":");
    put_string(&w, setup->scan[i].ssid);
    put_text(&w, ",\"rssi\":");
    put_decimal(&w, setup->scan[i].rssi);
    put_text(&w, ",\"auth\":");
    put_string(&w, get_auth_word(setup->scan[i].auth));
    put_character(&w, '}');
    if(w.is_full) {
      w.at = entry_start;
      break;
    }
  }
  w.end += 2;
  w.is_full = false;
  put_text(&w, "]}");
  reply_json(setup, reply, 200, &w);
}

/* POST /setup/scan */
static void answer_scan_start(sc_setup* setup, sc_setup_reply* reply) {
  const sc_setup_radio* radio = setup->radio;
  if(radio->scan_start(radio->ctx) != 0) {
    reply_error(setup, reply, 503, "radio busy");
    return;
  }
  writer w = start_writer(setup->reply_text, sizeof setup->reply_text);
  put_text(&w, "{\"busy\":true}");
  reply_json(setup, reply, 202, &w);
}

/* POST /setup/join */
static void answer_join(sc_setup* setup, const char* body, uint32_t length,
                        sc_setup_reply* reply) {
  if(setup->state == SC_SETUP_DONE) {
    reply_error(setup, reply, 409, "setup is done");
    return;
  }
  if(length > SC_SETUP_BODY_MAX) {
    reply_error(setup, reply, 400, "body: at most 1024 bytes");
    return;
  }
  sc_config_network network;
  char name[SC_CONFIG_NAME_MAX + 1];
  const char* refusal = parse_join(body, length, &network, name);
  if(refusal != NULL) {
    reply_error(setup, reply, 400, refusal);
    return;
  }
  const sc_setup_radio* radio = setup->radio;
  if(radio->join_start(radio->ctx, network.ssid, network.psk) != 0) {
    reply_error(setup, reply, 503, "radio busy");
    return;
  }
  setup->joining = network;
  memcpy(setup->name, name, sizeof setup->name);
  setup->state = SC_SETUP_JOINING;
  setup->reason = SC_SETUP_REASON_NONE;
  memset(setup->ipv4, 0, sizeof setup->ipv4);
  /* the next poll starts the join's clock */
  setup->is_join_timed = false;
  writer w = start_writer(setup->reply_text, sizeof setup->reply_text);
  put_text(&w, "{\"state\":\"joining\"}");
  reply_json(setup, reply, 202, &w);
}

/* true when setup has a LAN address to show (connected or done) */
static bool has_address(const sc_setup* setup) {
  return setup->state == SC_SETUP_CONNECTED || setup->state == SC_SETUP_DONE;
}

/* the fingerprint as a JSON value: its hex, or null when none */
static void put_fingerprint(writer* w, const sc_setup_device* device) {
  if(device->fingerprint[0] == 0) {
    put_text(w, "null");
    return;
  }
  put_string(w, device->fingerprint);
}

/* GET /setup/status */
static void answer_status(sc_setup* setup, sc_setup_reply* reply) {
  const sc_setup_device* device = setup->device;
  writer w = start_writer(setup->reply_text, sizeof setup->reply_text);
  put_text(&w, "{\"state\":");
  put_string(&w, get_state_word(setup->state));
  put_text(&w, ",\"reason\":");
  if(setup->reason == SC_SETUP_REASON_NONE) {
    put_text(&w, "null");
  } else {
    put_string(&w, get_reason_word(setup->reason));
  }
  put_text(&w, ",\"ip\":");
  if(has_address(setup)) {
    put_character(&w, '"');
    put_address(&w, setup->ipv4);
    put_character(&w, '"');
  } else {
    put_text(&w, "null");
  }
  put_text(&w, ",\"device\":");
  put_string(&w, device->ap_ssid);
  put_text(&w, ",\"kind\":");
  put_string(&w, get_kind_word(device->kind));
  put_text(&w, ",\"url\":");
  if(has_address(setup)) {
    put_url(&w, setup->ipv4);
  } else {
    put_text(&w, "null");
  }
  put_text(&w, ",\"fingerprint\":");
  put_fingerprint(&w, device);
  put_character(&w, '}');
  reply_json(setup, reply, 200, &w);
}

/* POST /setup/done: saves the joined network, the name and a new
 * pairing secret in one write; posted again, the same answer */
static void answer_done(sc_setup* setup, sc_setup_reply* reply) {
  switch(setup->state) {
    case SC_SETUP_DONE:
      reply->status = 200;
      reply->content_type = JSON_TYPE;
      /* safe: char to uint8_t keeps the bytes as they are */
      reply->body = (const uint8_t*)setup->done_reply;
      reply->body_length = setup->done_reply_length;
      return;
    case SC_SETUP_CONNECTED:
      break;
    case SC_SETUP_IDLE:
    case SC_SETUP_JOINING:
    case SC_SETUP_FAILED:
      reply_error(setup, reply, 409, "not connected");
      return;
  }
  /* the record so far (zeroed when there was none), the new network on
   * top; built aside (in setup, not on the stack), so a failed save
   * keeps the old one */
  sc_config* config = &setup->saving;
  *config = setup->config;
  if(sc_config_add_network(config, setup->joining.ssid, setup->joining.psk) !=
     0) {
    reply_error(setup, reply, 500, "bad network");
    return;
  }
  if(setup->name[0] != 0)
    memcpy(config->name, setup->name, sizeof config->name);
  const sc_setup_radio* radio = setup->radio;
  if(radio->fill_random(radio->ctx, config->pairing, sizeof config->pairing) !=
     0) {
    reply_error(setup, reply, 500, "no random numbers");
    return;
  }
  if(sc_config_save(setup->flash, config) != 0) {
    reply_error(setup, reply, 500, "flash write failed");
    return;
  }
  setup->config = *config;
  setup->has_config = true;
  setup->state = SC_SETUP_DONE;
  /* the next poll starts the AP's close clock */
  setup->is_done_timed = false;

  writer w = start_writer(setup->done_reply, sizeof setup->done_reply);
  put_text(&w, "{\"url\":");
  put_url(&w, setup->ipv4);
  put_text(&w, ",\"fingerprint\":");
  put_fingerprint(&w, setup->device);
  put_text(&w, ",\"pairing\":\"");
  for(uint32_t i = 0; i < sizeof config->pairing; i++)
    put_hex_byte(&w, config->pairing[i]);
  put_text(&w, "\"}");
  /* safe: at is never before the buffer's start */
  setup->done_reply_length = (uint32_t)(w.at - setup->done_reply);
  reply->status = 200;
  reply->content_type = JSON_TYPE;
  /* safe: char to uint8_t keeps the bytes as they are */
  reply->body = (const uint8_t*)setup->done_reply;
  reply->body_length = setup->done_reply_length;
}

/* ---- the public functions ----------------------------------------- */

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
  setup->reason = SC_SETUP_REASON_NONE;
  /* none, unreadable or from another version: setup starts empty (the
   * load zeroes config), and done writes a fresh record */
  setup->has_config = sc_config_load(flash, &setup->config) == SC_CONFIG_FOUND;
  return 0;
}

void sc_setup_handle(sc_setup* setup, const char* method, const char* host,
                     const char* path, const char* body, uint32_t body_length,
                     sc_setup_reply* reply) {
  reply->status = 500;
  reply->content_type = TEXT_TYPE;
  reply->body = NULL;
  reply->body_length = 0;
  reply->content_encoding = NULL;
  reply->location = NULL;
  /* a captive probe (captive.apple.com, connectivitycheck.gstatic.com,
   * any name: the AP's DNS answers them all with its own address) */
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

/* a join in progress: its outcome, or its timeout */
static void poll_join(sc_setup* setup, uint32_t now_ms) {
  if(setup->is_join_timed == false) {
    setup->is_join_timed = true;
    setup->join_started_ms = now_ms;
  }
  const sc_setup_radio* radio = setup->radio;
  sc_setup_reason reason = SC_SETUP_REASON_OTHER;
  uint8_t ipv4[4] = {0, 0, 0, 0};
  switch(radio->join_poll(radio->ctx, &reason, ipv4)) {
    case SC_SETUP_JOIN_BUSY:
      /* unsigned subtraction: right even when the clock wrapped */
      if(now_ms - setup->join_started_ms >= SC_SETUP_JOIN_TIMEOUT_MS) {
        setup->state = SC_SETUP_FAILED;
        setup->reason = SC_SETUP_REASON_TIMEOUT;
      }
      break;
    case SC_SETUP_JOIN_CONNECTED:
      setup->state = SC_SETUP_CONNECTED;
      memcpy(setup->ipv4, ipv4, sizeof setup->ipv4);
      break;
    case SC_SETUP_JOIN_FAILED:
      setup->state = SC_SETUP_FAILED;
      setup->reason = reason;
      if(reason == SC_SETUP_REASON_NONE) setup->reason = SC_SETUP_REASON_OTHER;
      break;
  }
}

/* connected, not saved yet: a lost link turns into a failure */
static void poll_link(sc_setup* setup) {
  const sc_setup_radio* radio = setup->radio;
  sc_setup_reason reason = SC_SETUP_REASON_OTHER;
  uint8_t ipv4[4] = {0, 0, 0, 0};
  switch(radio->join_poll(radio->ctx, &reason, ipv4)) {
    case SC_SETUP_JOIN_BUSY:
      break;
    case SC_SETUP_JOIN_CONNECTED:
      memcpy(setup->ipv4, ipv4, sizeof setup->ipv4);
      break;
    case SC_SETUP_JOIN_FAILED:
      setup->state = SC_SETUP_FAILED;
      setup->reason = reason;
      if(reason == SC_SETUP_REASON_NONE) setup->reason = SC_SETUP_REASON_OTHER;
      memset(setup->ipv4, 0, sizeof setup->ipv4);
      break;
  }
}

/* saved: the AP closes SC_SETUP_CLOSE_AFTER_MS later */
static void poll_close(sc_setup* setup, uint32_t now_ms) {
  if(setup->is_ap_closed) return;
  if(setup->is_done_timed == false) {
    setup->is_done_timed = true;
    setup->done_ms = now_ms;
    return;
  }
  if(now_ms - setup->done_ms < SC_SETUP_CLOSE_AFTER_MS) return;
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
      poll_link(setup);
      break;
    case SC_SETUP_DONE:
      poll_close(setup, now_ms);
      break;
  }
}

bool sc_setup_has_network(const sc_setup* setup) {
  return setup->has_config && setup->config.network_count > 0;
}

const sc_config* sc_setup_saved_config(const sc_setup* setup) {
  if(setup->has_config == false) return NULL;
  return &setup->config;
}

bool sc_setup_is_ap_closed(const sc_setup* setup) {
  return setup->is_ap_closed;
}
