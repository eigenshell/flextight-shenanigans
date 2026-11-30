/* SPDX-License-Identifier: GPL-2.0-or-later */
/* sc_update.h: the manifest read line by line in its fixed order, its
 * signature checked over the bytes before the sig line, its build put in
 * order with the running one, then the state moves idle -> checking ->
 * idle (or failed) and, on Install, idle -> downloading -> verifying ->
 * ready (or failed). The status JSON is written here too, so every
 * Sancho answers GET /api/update alike. */
#include "sc_update.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* the manifest's first line: the format and its revision */
#define MAGIC_LINE "sancho-update 1"
/* the only scheme an image comes by (no plain-http fallback) */
#define HTTPS_PREFIX "https://"
/* the hex digits of a SHA-256 and of a signature */
#define SHA256_HEX_DIGITS (2 * SC_SHA256_BYTES)
#define SIGNATURE_HEX_DIGITS (2 * SC_UPDATE_SIGNATURE_BYTES)
/* the digits of 4294967295, the largest build and size */
#define DECIMAL_DIGITS_MAX 10

/* The fields before the changelog, in the manifest's order. */
typedef enum field {
  FIELD_VERSION,
  FIELD_BUILD,
  FIELD_CHANNEL,
  FIELD_SIZE,
  FIELD_SHA256,
  FIELD_URL
} field;
/* their keys, in field order */
static const char* const FIELD_KEYS[] = {"version", "build",  "channel",
                                         "size",    "sha256", "url"};
#define FIELD_COUNT (sizeof FIELD_KEYS / sizeof FIELD_KEYS[0])

/* One line of the manifest, without its "\n". */
typedef struct line {
  /* its first byte */
  const char* text;
  /* its bytes */
  uint32_t length;
  /* its number from 1 (for the messages) */
  uint32_t number;
  /* where it starts in the manifest */
  uint32_t offset;
} line;

/* The manifest's lines one after another. */
typedef struct line_reader {
  /* the whole manifest; it ends with "\n" (checked first) */
  const char* text;
  uint32_t length;
  /* where the next line starts */
  uint32_t at;
  /* the lines read so far */
  uint32_t count;
} line_reader;

const char* sc_update_channel_name(sc_update_channel channel) {
  switch(channel) {
    case SC_UPDATE_CHANNEL_RELEASE:
      return "release";
    case SC_UPDATE_CHANNEL_MAIN:
      return "main";
  }
  return "release";
}

int32_t sc_update_channel_from_name(const char* name,
                                    sc_update_channel* channel) {
  if(strcmp(name, "release") == 0) {
    *channel = SC_UPDATE_CHANNEL_RELEASE;
    return 0;
  }
  if(strcmp(name, "main") == 0) {
    *channel = SC_UPDATE_CHANNEL_MAIN;
    return 0;
  }
  return -1;
}

static const char* state_name(sc_update_state state) {
  switch(state) {
    case SC_UPDATE_IDLE:
      return "idle";
    case SC_UPDATE_CHECKING:
      return "checking";
    case SC_UPDATE_DOWNLOADING:
      return "downloading";
    case SC_UPDATE_VERIFYING:
      return "verifying";
    case SC_UPDATE_READY:
      return "ready";
    case SC_UPDATE_FAILED:
      return "failed";
  }
  return "failed";
}

/* The next line into *next; false at the manifest's end. */
static bool read_line(line_reader* reader, line* next) {
  if(reader->at >= reader->length) return false;
  uint32_t end = reader->at;
  while(reader->text[end] != '\n') end++;
  next->text = reader->text + reader->at;
  next->length = end - reader->at;
  next->offset = reader->at;
  next->number = ++reader->count;
  reader->at = end + 1;
  return true;
}

/* true when the line is "<key> <value>": *value and *value_length then
 * hold the value (maybe empty: checked by has_clean_edges). */
static bool split_line(const line* current, const char* key, const char** value,
                       uint32_t* value_length) {
  size_t key_length = strlen(key);
  if(current->length <= key_length) return false;
  if(memcmp(current->text, key, key_length) != 0) return false;
  if(current->text[key_length] != ' ') return false;
  /* safe: key_length < current->length, a uint32_t */
  *value = current->text + key_length + 1;
  *value_length = current->length - (uint32_t)key_length - 1;
  return true;
}

/* A value is never empty, and has no space at its start or end. */
static bool has_clean_edges(const char* value, uint32_t length) {
  if(length == 0) return false;
  return value[0] != ' ' && value[length - 1] != ' ';
}

static bool is_printable_ascii(const char* text, uint32_t length) {
  for(uint32_t i = 0; i < length; i++) {
    uint8_t byte = (uint8_t)text[i];
    if(byte < 0x20 || byte > 0x7E) return false;
  }
  return true;
}

/* Well-formed UTF-8 (Unicode's table 3-7: no overlong forms, no
 * surrogates, nothing past U+10FFFF) without control characters. */
static bool is_utf8_text(const char* text, uint32_t length) {
  uint32_t i = 0;
  while(i < length) {
    uint8_t lead = (uint8_t)text[i];
    /* the continuation bytes the lead byte announces, and the range
     * the first of them must be in (the rest are 0x80..0xBF) */
    uint32_t follow = 0;
    uint8_t low = 0x80, high = 0xBF;
    if(lead < 0x20 || lead == 0x7F) return false;
    if(lead < 0x80) {
      i++;
      continue;
    }
    if(lead >= 0xC2 && lead <= 0xDF) {
      follow = 1;
    } else if(lead >= 0xE0 && lead <= 0xEF) {
      follow = 2;
      if(lead == 0xE0) low = 0xA0;
      if(lead == 0xED) high = 0x9F;
    } else if(lead >= 0xF0 && lead <= 0xF4) {
      follow = 3;
      if(lead == 0xF0) low = 0x90;
      if(lead == 0xF4) high = 0x8F;
    } else {
      return false;
    }
    if(length - i - 1 < follow) return false;
    for(uint32_t k = 1; k <= follow; k++) {
      uint8_t next = (uint8_t)text[i + k];
      if(k == 1 && (next < low || next > high)) return false;
      if(k > 1 && (next < 0x80 || next > 0xBF)) return false;
    }
    /* C1 controls: U+0080..U+009F, written 0xC2 0x80..0x9F */
    if(lead == 0xC2 && (uint8_t)text[i + 1] < 0xA0) return false;
    i += 1 + follow;
  }
  return true;
}

/* One lower-case hex digit's value, or -1. */
static int32_t hex_digit(char digit) {
  if(digit >= '0' && digit <= '9') return digit - '0';
  if(digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
  return -1;
}

/* Exactly 2 * out_bytes lower-case hex digits into out. 0 or -1. */
static int32_t read_hex(const char* text, uint32_t length, uint8_t* out,
                        uint32_t out_bytes) {
  if(length != 2 * out_bytes) return -1;
  for(uint32_t i = 0; i < out_bytes; i++) {
    int32_t high = hex_digit(text[2 * i]);
    int32_t low = hex_digit(text[2 * i + 1]);
    if(high < 0 || low < 0) return -1;
    /* the first digit is the byte's top four bits, the second its
     * bottom four */
    out[i] = (uint8_t)((high << 4) | low);
  }
  return 0;
}

/* A decimal number (a build, a size), 1..4294967295, no leading zero.
 * 0 or -1. */
static int32_t read_decimal(const char* text, uint32_t length,
                            uint32_t* number) {
  if(length > DECIMAL_DIGITS_MAX || text[0] == '0') return -1;
  uint64_t value = 0;
  for(uint32_t i = 0; i < length; i++) {
    if(text[i] < '0' || text[i] > '9') return -1;
    value = value * 10 + (uint64_t)(text[i] - '0');
  }
  if(value > UINT32_MAX) return -1;
  /* safe: just checked to fit */
  *number = (uint32_t)value;
  return 0;
}

static bool is_version_character(char character) {
  if(character >= '0' && character <= '9') return true;
  if(character >= 'a' && character <= 'z') return true;
  if(character >= 'A' && character <= 'Z') return true;
  return strchr(".+_-", character) != NULL;
}

/* The characters a URL is written with (RFC 3986: unreserved, reserved
 * and '%'): no space, no quote, no backslash. */
static bool is_url_character(char character) {
  if(character >= '0' && character <= '9') return true;
  if(character >= 'a' && character <= 'z') return true;
  if(character >= 'A' && character <= 'Z') return true;
  return strchr("-._~:/?#[]@!$&'()*+,;=%", character) != NULL;
}

/* A URL's host (and port): letters, digits, '.', '-' and ':'. */
static bool is_host_character(char character) {
  if(character >= '0' && character <= '9') return true;
  if(character >= 'a' && character <= 'z') return true;
  if(character >= 'A' && character <= 'Z') return true;
  return character == '.' || character == '-' || character == ':';
}

/* https://<host>/<path>: a host, then a path of at least one character
 * after its '/', all of it URL characters. */
static bool is_https_url(const char* value, uint32_t length) {
  size_t prefix_length = strlen(HTTPS_PREFIX);
  if(length <= prefix_length) return false;
  if(memcmp(value, HTTPS_PREFIX, prefix_length) != 0) return false;
  /* safe: prefix_length is 8 */
  uint32_t at = (uint32_t)prefix_length;
  uint32_t host_start = at;
  while(at < length && value[at] != '/') {
    if(is_host_character(value[at]) == false) return false;
    at++;
  }
  if(at == host_start || at + 1 >= length) return false;
  for(uint32_t i = at; i < length; i++) {
    if(is_url_character(value[i]) == false) return false;
  }
  return true;
}

/* value (length bytes, no NUL) copied into out with a NUL. */
static void copy_text(char* out, const char* value, uint32_t length) {
  memcpy(out, value, length);
  out[length] = 0;
}

/* One field's value into the manifest. 0, or -1 (error). */
static int32_t read_field(field which, const char* value, uint32_t length,
                          uint32_t number, sc_update_manifest* manifest,
                          ft_err* error) {
  switch(which) {
    case FIELD_VERSION:
      if(length >= SC_UPDATE_VERSION_MAX) {
        return ft_fail(error, "manifest line %lu: version too long",
                       (unsigned long)number);
      }
      for(uint32_t i = 0; i < length; i++) {
        if(is_version_character(value[i]) == false) {
          return ft_fail(error, "manifest line %lu: bad version",
                         (unsigned long)number);
        }
      }
      copy_text(manifest->version, value, length);
      return 0;
    case FIELD_BUILD:
      if(read_decimal(value, length, &manifest->build) != 0) {
        return ft_fail(error, "manifest line %lu: bad build",
                       (unsigned long)number);
      }
      return 0;
    case FIELD_CHANNEL: {
      char name[8];
      if(length >= sizeof name) {
        return ft_fail(error, "manifest line %lu: unknown channel",
                       (unsigned long)number);
      }
      copy_text(name, value, length);
      if(sc_update_channel_from_name(name, &manifest->channel) != 0) {
        return ft_fail(error, "manifest line %lu: unknown channel",
                       (unsigned long)number);
      }
      return 0;
    }
    case FIELD_SIZE:
      if(read_decimal(value, length, &manifest->size_bytes) != 0) {
        return ft_fail(error, "manifest line %lu: bad size",
                       (unsigned long)number);
      }
      return 0;
    case FIELD_SHA256:
      if(read_hex(value, length, manifest->sha256, SC_SHA256_BYTES) != 0) {
        return ft_fail(error, "manifest line %lu: sha256 is not %d hex digits",
                       (unsigned long)number, SHA256_HEX_DIGITS);
      }
      return 0;
    case FIELD_URL:
      if(length >= SC_UPDATE_URL_MAX) {
        return ft_fail(error, "manifest line %lu: url too long",
                       (unsigned long)number);
      }
      if(is_https_url(value, length) == false) {
        return ft_fail(error, "manifest line %lu: url is not https://host/path",
                       (unsigned long)number);
      }
      copy_text(manifest->url, value, length);
      return 0;
  }
  return ft_fail(error, "manifest: unknown field");
}

/* One changelog line added to the manifest's changelog, "\n" before it
 * unless it is the first. 0, or -1 (error). */
static int32_t add_changelog(const char* value, uint32_t length,
                             uint32_t number, sc_update_manifest* manifest,
                             ft_err* error) {
  if(length >= SC_UPDATE_CHANGELOG_LINE_MAX) {
    return ft_fail(error, "manifest line %lu: changelog line too long",
                   (unsigned long)number);
  }
  if(is_utf8_text(value, length) == false) {
    return ft_fail(error, "manifest line %lu: changelog is not UTF-8 text",
                   (unsigned long)number);
  }
  size_t used = strlen(manifest->changelog);
  size_t separator = used > 0 ? 1 : 0;
  if(used + separator + length >= SC_UPDATE_CHANGELOG_MAX) {
    return ft_fail(error, "manifest line %lu: changelog too long",
                   (unsigned long)number);
  }
  if(separator > 0) manifest->changelog[used++] = '\n';
  copy_text(manifest->changelog + used, value, length);
  return 0;
}

int32_t sc_update_parse_manifest(const char* text, uint32_t length,
                                 sc_update_manifest* manifest, ft_err* error) {
  memset(manifest, 0, sizeof *manifest);
  if(length == 0 || length > SC_UPDATE_MANIFEST_MAX) {
    return ft_fail(error, "manifest: %lu bytes, not 1..%d",
                   (unsigned long)length, SC_UPDATE_MANIFEST_MAX);
  }
  if(text[length - 1] != '\n') {
    return ft_fail(error, "manifest: its last line has no newline");
  }
  line_reader reader = {text, length, 0, 0};
  line current;
  read_line(&reader, &current);
  if(current.length != strlen(MAGIC_LINE) ||
     memcmp(current.text, MAGIC_LINE, current.length) != 0) {
    return ft_fail(error, "manifest line 1: not \"%s\"", MAGIC_LINE);
  }
  for(uint32_t index = 0; index < FIELD_COUNT; index++) {
    const char* value;
    uint32_t value_length;
    bool has_line = read_line(&reader, &current);
    if(has_line == false || split_line(&current, FIELD_KEYS[index], &value,
                                       &value_length) == false) {
      /* the line that is wrong, or the one missing after the last */
      uint32_t number = has_line ? current.number : reader.count + 1;
      return ft_fail(error, "manifest line %lu: expected \"%s\"",
                     (unsigned long)number, FIELD_KEYS[index]);
    }
    if(has_clean_edges(value, value_length) == false ||
       is_printable_ascii(value, value_length) == false) {
      return ft_fail(error, "manifest line %lu: bad %s value",
                     (unsigned long)current.number, FIELD_KEYS[index]);
    }
    /* safe: index < FIELD_COUNT, in field order */
    if(read_field((field)index, value, value_length, current.number, manifest,
                  error) != 0) {
      return -1;
    }
  }
  const char* value;
  uint32_t value_length;
  bool has_line = read_line(&reader, &current);
  while(has_line && split_line(&current, "changelog", &value, &value_length)) {
    if(has_clean_edges(value, value_length) == false) {
      return ft_fail(error, "manifest line %lu: bad changelog value",
                     (unsigned long)current.number);
    }
    if(add_changelog(value, value_length, current.number, manifest, error) !=
       0) {
      return -1;
    }
    has_line = read_line(&reader, &current);
  }
  if(has_line == false ||
     split_line(&current, "sig", &value, &value_length) == false) {
    return ft_fail(error,
                   "manifest line %lu: expected \"changelog\" or \"sig\"",
                   (unsigned long)reader.count + (has_line ? 0 : 1));
  }
  if(read_hex(value, value_length, manifest->signature,
              SC_UPDATE_SIGNATURE_BYTES) != 0) {
    return ft_fail(error, "manifest line %lu: sig is not %d hex digits",
                   (unsigned long)current.number, SIGNATURE_HEX_DIGITS);
  }
  manifest->signed_bytes = current.offset;
  if(read_line(&reader, &current)) {
    return ft_fail(error, "manifest line %lu: nothing may follow sig",
                   (unsigned long)current.number);
  }
  return 0;
}

int32_t sc_update_check_signature(
  const char* text, const sc_update_manifest* manifest, const sc_sha256* sha256,
  sc_update_verify* verify, void* verify_context,
  const uint8_t public_key[SC_UPDATE_PUBLIC_KEY_BYTES], ft_err* error) {
  uint8_t digest[SC_SHA256_BYTES];
  /* the same bytes, seen as bytes rather than characters */
  const uint8_t* signed_bytes = (const uint8_t*)text;
  if(sha256->start(sha256->context) != 0 ||
     sha256->add(sha256->context, signed_bytes, manifest->signed_bytes) != 0 ||
     sha256->finish(sha256->context, digest) != 0) {
    return ft_fail(error, "manifest: SHA-256 failed");
  }
  if(verify(verify_context, public_key, digest, manifest->signature) == false) {
    return ft_fail(error, "manifest: the signature does not verify");
  }
  return 0;
}

static uint32_t progress_bytes(const sc_update* update);

/* the watcher told: what GET answers changed */
static void tell(sc_update* update) {
  const sc_update_config* config = &update->config;
  update->told_percent = 0;
  if(config->changed != NULL) config->changed(config->changed_context);
}

/* the update's new state, its other fields already set; told */
static void set_state(sc_update* update, sc_update_state state) {
  update->state = state;
  tell(update);
}

/* the progress told again once it reached another whole percent */
static void tell_progress(sc_update* update) {
  uint32_t size = update->available.size_bytes;
  if(size == 0) return;
  /* safe: at most 100 */
  uint32_t percent = (uint32_t)((uint64_t)progress_bytes(update) * 100 / size);
  if(percent == update->told_percent) return;
  tell(update);
  update->told_percent = percent;
}

void sc_update_init(sc_update* update, const sc_update_config* config,
                    sc_update_channel channel) {
  memset(update, 0, sizeof *update);
  update->config = *config;
  update->channel = channel;
  update->boot_channel = channel;
  /* a start is a change too (ftwebd's restart into an update runs init
   * again, its event stream still open) */
  set_state(update, SC_UPDATE_IDLE);
}

/* idle or failed: a check or a channel change may start */
static bool is_settled(const sc_update* update) {
  return update->state == SC_UPDATE_IDLE || update->state == SC_UPDATE_FAILED;
}

int32_t sc_update_begin_check(sc_update* update, ft_err* error) {
  if(is_settled(update) == false) {
    return ft_fail(error, "the update is %s", state_name(update->state));
  }
  set_state(update, SC_UPDATE_CHECKING);
  return 0;
}

/* Failed (update->error already says why); nothing available. -1. */
static int32_t fail_check(sc_update* update) {
  update->has_available = false;
  set_state(update, SC_UPDATE_FAILED);
  return -1;
}

int32_t sc_update_take_manifest(sc_update* update, const char* text,
                                uint32_t length) {
  const sc_update_config* config = &update->config;
  sc_update_manifest* manifest = &update->available;
  if(update->state != SC_UPDATE_CHECKING) return -1;
  /* parsed straight into available (no second manifest on the stack:
   * the Pico's is small); has_available says whether it counts */
  update->has_available = false;
  if(sc_update_parse_manifest(text, length, manifest, &update->error) != 0) {
    return fail_check(update);
  }
  if(sc_update_check_signature(text, manifest, config->sha256, config->verify,
                               config->verify_context, config->public_key,
                               &update->error) != 0) {
    return fail_check(update);
  }
  if(manifest->channel != update->channel) {
    ft_fail(&update->error, "the manifest is for channel %s, not %s",
            sc_update_channel_name(manifest->channel),
            sc_update_channel_name(update->channel));
    return fail_check(update);
  }
  if(manifest->size_bytes > config->slot->size) {
    ft_fail(
      &update->error, "the image (%lu bytes) does not fit the slot (%lu bytes)",
      (unsigned long)manifest->size_bytes, (unsigned long)config->slot->size);
    return fail_check(update);
  }
  /* on the channel the firmware started on only a newer build is
   * offered: a check never goes down by itself. On another one, which
   * only the user's switch makes, any other version: the only way down
   * (spec: downgrade only by switching channel explicitly) */
  if(update->channel == update->boot_channel) {
    update->has_available = manifest->build > config->current_build;
  } else {
    update->has_available =
      strcmp(manifest->version, config->current_version) != 0;
  }
  update->error.message[0] = 0;
  set_state(update, SC_UPDATE_IDLE);
  return 0;
}

void sc_update_fail_check(sc_update* update, const char* reason) {
  if(update->state != SC_UPDATE_CHECKING) return;
  ft_fail(&update->error, "%s", reason);
  fail_check(update);
}

int32_t sc_update_set_channel(sc_update* update, sc_update_channel channel,
                              ft_err* error) {
  if(is_settled(update) == false) {
    return ft_fail(error, "the update is %s", state_name(update->state));
  }
  update->channel = channel;
  update->has_available = false;
  update->error.message[0] = 0;
  set_state(update, SC_UPDATE_IDLE);
  return 0;
}

sc_update_install sc_update_begin_install(sc_update* update) {
  const sc_update_config* config = &update->config;
  if(update->state != SC_UPDATE_IDLE) return SC_UPDATE_INSTALL_NOT_IDLE;
  if(update->has_available == false) return SC_UPDATE_INSTALL_NONE;
  if(config->is_busy(config->busy_context)) return SC_UPDATE_INSTALL_BUSY;
  if(sc_slot_start(&update->writer, config->slot, config->sha256,
                   update->available.size_bytes, update->available.sha256,
                   &update->error) != 0) {
    set_state(update, SC_UPDATE_FAILED);
    return SC_UPDATE_INSTALL_FAILED;
  }
  update->error.message[0] = 0;
  set_state(update, SC_UPDATE_DOWNLOADING);
  return SC_UPDATE_INSTALL_STARTED;
}

int32_t sc_update_add(sc_update* update, const uint8_t* data, uint32_t length) {
  if(update->state != SC_UPDATE_DOWNLOADING) return -1;
  if(sc_slot_add(&update->writer, data, length, &update->error) != 0) {
    set_state(update, SC_UPDATE_FAILED);
    return -1;
  }
  tell_progress(update);
  return 0;
}

int32_t sc_update_finish(sc_update* update) {
  if(update->state != SC_UPDATE_DOWNLOADING) return -1;
  if(sc_slot_finish(&update->writer, &update->error) != 0) {
    set_state(update, SC_UPDATE_FAILED);
    return -1;
  }
  set_state(update, SC_UPDATE_VERIFYING);
  return 0;
}

sc_update_state sc_update_verify_step(sc_update* update) {
  if(update->state != SC_UPDATE_VERIFYING) return update->state;
  switch(sc_slot_read_back(&update->writer, SC_UPDATE_VERIFY_STEP_BYTES,
                           &update->error)) {
    case SC_SLOT_MORE:
      tell_progress(update);
      break;
    case SC_SLOT_DONE:
      set_state(update, SC_UPDATE_READY);
      break;
    case SC_SLOT_FAILED:
      set_state(update, SC_UPDATE_FAILED);
      break;
  }
  return update->state;
}

void sc_update_fail_download(sc_update* update, const char* reason) {
  if(update->state != SC_UPDATE_DOWNLOADING) return;
  sc_slot_abort(&update->writer);
  ft_fail(&update->error, "%s", reason);
  set_state(update, SC_UPDATE_FAILED);
}

bool sc_update_may_restart(sc_update* update) {
  const sc_update_config* config = &update->config;
  if(update->state != SC_UPDATE_READY) return false;
  return config->is_busy(config->busy_context) == false;
}

/* JSON text being written into a buffer of fixed size. */
typedef struct json_out {
  /* the buffer and its bytes */
  char* out;
  uint32_t capacity;
  /* bytes written (without the NUL) */
  uint32_t length;
  /* something did not fit: the text is cut */
  bool is_full;
} json_out;

static void put_bytes(json_out* json, const char* text, uint32_t length) {
  if(json->is_full) return;
  /* the NUL needs one byte more */
  if(length >= json->capacity - json->length) {
    json->is_full = true;
    return;
  }
  memcpy(json->out + json->length, text, length);
  json->length += length;
  json->out[json->length] = 0;
}

static void put_text(json_out* json, const char* text) {
  /* safe: our own texts, all far shorter than 4 GB */
  put_bytes(json, text, (uint32_t)strlen(text));
}

/* text as a JSON string with its quotes: '"' and '\\' escaped, "\n" as
 * \n, the other control characters as \u00XX; UTF-8 as it is. */
static void put_string(json_out* json, const char* text) {
  static const char HEX[] = "0123456789abcdef";
  put_text(json, "\"");
  for(const char* at = text; *at != 0; at++) {
    uint8_t byte = (uint8_t)*at;
    if(byte == '"' || byte == '\\') {
      char escaped[2] = {'\\', *at};
      put_bytes(json, escaped, 2);
    } else if(byte == '\n') {
      put_text(json, "\\n");
    } else if(byte < 0x20) {
      /* the byte's top four bits, then its bottom four, as hex */
      char escaped[6] = {'\\', 'u', '0', '0', HEX[byte >> 4], HEX[byte & 15]};
      put_bytes(json, escaped, 6);
    } else {
      put_bytes(json, at, 1);
    }
  }
  put_text(json, "\"");
}

/* value in decimal */
static void put_number(json_out* json, uint32_t value) {
  char digits[DECIMAL_DIGITS_MAX];
  uint32_t count = 0;
  do {
    /* safe: one digit, 0..9 */
    digits[count++] = (char)('0' + value % 10);
    value /= 10;
  } while(value > 0);
  /* the digits came lowest first: written the other way round */
  while(count > 0) put_bytes(json, &digits[--count], 1);
}

/* the progress field's value (sc_update_write_status) */
static uint32_t progress_bytes(const sc_update* update) {
  switch(update->state) {
    case SC_UPDATE_DOWNLOADING:
      return update->writer.received_bytes;
    case SC_UPDATE_VERIFYING:
      return update->writer.read_back_bytes;
    case SC_UPDATE_READY:
      return update->available.size_bytes;
    case SC_UPDATE_IDLE:
    case SC_UPDATE_CHECKING:
    case SC_UPDATE_FAILED:
      return 0;
  }
  return 0;
}

int32_t sc_update_write_status(const sc_update* update, char* out,
                               uint32_t capacity) {
  json_out json = {out, capacity, 0, capacity == 0};
  if(capacity > 0) out[0] = 0;
  put_text(&json, "{\"current\":");
  put_string(&json, update->config.current_version);
  put_text(&json, ",\"current_build\":");
  put_number(&json, update->config.current_build);
  put_text(&json, ",\"channel\":");
  put_string(&json, sc_update_channel_name(update->channel));
  put_text(&json, ",\"available\":");
  if(update->has_available) {
    put_text(&json, "{\"version\":");
    put_string(&json, update->available.version);
    put_text(&json, ",\"build\":");
    put_number(&json, update->available.build);
    put_text(&json, ",\"size\":");
    put_number(&json, update->available.size_bytes);
    put_text(&json, ",\"changelog\":");
    put_string(&json, update->available.changelog);
    put_text(&json, "}");
  } else {
    put_text(&json, "null");
  }
  put_text(&json, ",\"state\":");
  put_string(&json, state_name(update->state));
  put_text(&json, ",\"progress\":");
  put_number(&json, progress_bytes(update));
  put_text(&json, ",\"error\":");
  if(update->state == SC_UPDATE_FAILED) {
    put_string(&json, update->error.message);
  } else {
    put_text(&json, "null");
  }
  put_text(&json, "}");
  if(json.is_full) return -1;
  /* safe: length < capacity, a uint32_t well under 2 GB */
  return (int32_t)json.length;
}
