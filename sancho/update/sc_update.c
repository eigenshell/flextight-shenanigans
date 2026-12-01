/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_update.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define MAGIC_LINE "sancho-update 1"
#define HTTPS_PREFIX "https://"
#define HTTPS_PREFIX_LENGTH (sizeof HTTPS_PREFIX - 1)
#define SHA256_HEX_DIGITS (2 * SC_SHA256_BYTES)
#define SIGNATURE_HEX_DIGITS (2 * SC_UPDATE_SIGNATURE_BYTES)
#define UINT32_DECIMAL_DIGITS_MAX 10

typedef enum field {
  FIELD_VERSION,
  FIELD_BUILD,
  FIELD_CHANNEL,
  FIELD_SIZE,
  FIELD_SHA256,
  FIELD_URL
} field;
static const char* const FIELD_KEYS[] = {"version", "build",  "channel",
                                         "size",    "sha256", "url"};
#define FIELD_COUNT (sizeof FIELD_KEYS / sizeof FIELD_KEYS[0])

typedef struct line {
  const char* text;
  uint32_t length;
  uint32_t number;
  uint32_t offset;
} line;

typedef struct line_reader {
  const char* text;
  uint32_t length;
  uint32_t at;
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

static bool split_line(const line* current, const char* key, const char** value,
                       uint32_t* value_length) {
  size_t key_length = strlen(key);
  if(current->length <= key_length) return false;
  if(memcmp(current->text, key, key_length) != 0) return false;
  if(current->text[key_length] != ' ') return false;
  *value = current->text + key_length + 1;
  *value_length = current->length - (uint32_t)key_length - 1;
  return true;
}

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

static bool is_c1_control(uint8_t lead, uint8_t second) {
  return lead == 0xC2 && second < 0xA0;
}

static bool is_well_formed_utf8_without_controls(const char* text,
                                                 uint32_t length) {
  uint32_t i = 0;
  while(i < length) {
    uint8_t lead = (uint8_t)text[i];
    uint32_t continuation_count = 0;
    uint8_t first_continuation_low = 0x80, first_continuation_high = 0xBF;
    if(lead < 0x20 || lead == 0x7F) return false;
    if(lead < 0x80) {
      i++;
      continue;
    }
    if(lead >= 0xC2 && lead <= 0xDF) {
      continuation_count = 1;
    } else if(lead >= 0xE0 && lead <= 0xEF) {
      continuation_count = 2;
      if(lead == 0xE0) first_continuation_low = 0xA0;
      if(lead == 0xED) first_continuation_high = 0x9F;
    } else if(lead >= 0xF0 && lead <= 0xF4) {
      continuation_count = 3;
      if(lead == 0xF0) first_continuation_low = 0x90;
      if(lead == 0xF4) first_continuation_high = 0x8F;
    } else {
      return false;
    }
    if(length - i - 1 < continuation_count) return false;
    for(uint32_t k = 1; k <= continuation_count; k++) {
      uint8_t next = (uint8_t)text[i + k];
      if(k == 1 &&
         (next < first_continuation_low || next > first_continuation_high))
        return false;
      if(k > 1 && (next < 0x80 || next > 0xBF)) return false;
    }
    if(is_c1_control(lead, (uint8_t)text[i + 1])) return false;
    i += 1 + continuation_count;
  }
  return true;
}

static int32_t hex_digit(char digit) {
  if(digit >= '0' && digit <= '9') return digit - '0';
  if(digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
  return -1;
}

static int32_t read_hex(const char* text, uint32_t length, uint8_t* out,
                        uint32_t out_bytes) {
  if(length != 2 * out_bytes) return -1;
  for(uint32_t i = 0; i < out_bytes; i++) {
    int32_t high = hex_digit(text[2 * i]);
    int32_t low = hex_digit(text[2 * i + 1]);
    if(high < 0 || low < 0) return -1;
    out[i] = (uint8_t)((high << 4) | low);
  }
  return 0;
}

static int32_t read_decimal(const char* text, uint32_t length,
                            uint32_t* number) {
  if(length > UINT32_DECIMAL_DIGITS_MAX || text[0] == '0') return -1;
  uint64_t value = 0;
  for(uint32_t i = 0; i < length; i++) {
    if(text[i] < '0' || text[i] > '9') return -1;
    value = value * 10 + (uint64_t)(text[i] - '0');
  }
  if(value > UINT32_MAX) return -1;
  *number = (uint32_t)value;
  return 0;
}

static bool is_version_character(char character) {
  if(character >= '0' && character <= '9') return true;
  if(character >= 'a' && character <= 'z') return true;
  if(character >= 'A' && character <= 'Z') return true;
  return strchr(".+_-", character) != NULL;
}

static bool is_url_character(char character) {
  if(character >= '0' && character <= '9') return true;
  if(character >= 'a' && character <= 'z') return true;
  if(character >= 'A' && character <= 'Z') return true;
  return strchr("-._~:/?#[]@!$&'()*+,;=%", character) != NULL;
}

static bool is_host_character(char character) {
  if(character >= '0' && character <= '9') return true;
  if(character >= 'a' && character <= 'z') return true;
  if(character >= 'A' && character <= 'Z') return true;
  return character == '.' || character == '-' || character == ':';
}

static bool is_https_url(const char* value, uint32_t length) {
  if(length <= HTTPS_PREFIX_LENGTH) return false;
  if(memcmp(value, HTTPS_PREFIX, HTTPS_PREFIX_LENGTH) != 0) return false;
  uint32_t at = HTTPS_PREFIX_LENGTH;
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

static void copy_text(char* out, const char* value, uint32_t length) {
  memcpy(out, value, length);
  out[length] = 0;
}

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

static int32_t add_changelog(const char* value, uint32_t length,
                             uint32_t number, sc_update_manifest* manifest,
                             ft_err* error) {
  if(length >= SC_UPDATE_CHANGELOG_LINE_MAX) {
    return ft_fail(error, "manifest line %lu: changelog line too long",
                   (unsigned long)number);
  }
  if(is_well_formed_utf8_without_controls(value, length) == false) {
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
      uint32_t wrong_or_missing_line_number =
        has_line ? current.number : reader.count + 1;
      return ft_fail(error, "manifest line %lu: expected \"%s\"",
                     (unsigned long)wrong_or_missing_line_number,
                     FIELD_KEYS[index]);
    }
    if(has_clean_edges(value, value_length) == false ||
       is_printable_ascii(value, value_length) == false) {
      return ft_fail(error, "manifest line %lu: bad %s value",
                     (unsigned long)current.number, FIELD_KEYS[index]);
    }
    field which = (field)index;
    if(read_field(which, value, value_length, current.number, manifest,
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

static void tell_watcher_get_answer_changed(sc_update* update) {
  const sc_update_config* config = &update->config;
  update->last_told_progress_whole_percent = 0;
  if(config->on_status_changed_or_null != NULL)
    config->on_status_changed_or_null(config->status_changed_context);
}

static void set_state_and_tell(sc_update* update, sc_update_state state) {
  update->state = state;
  tell_watcher_get_answer_changed(update);
}

static void tell_progress_at_each_whole_percent(sc_update* update) {
  uint32_t size = update->available.size_bytes;
  if(size == 0) return;
  uint32_t percent_up_to_100 =
    (uint32_t)((uint64_t)progress_bytes(update) * 100 / size);
  if(percent_up_to_100 == update->last_told_progress_whole_percent) return;
  tell_watcher_get_answer_changed(update);
  update->last_told_progress_whole_percent = percent_up_to_100;
}

void sc_update_init(sc_update* update, const sc_update_config* config,
                    sc_update_channel channel) {
  memset(update, 0, sizeof *update);
  update->config = *config;
  update->channel = channel;
  update->boot_channel = channel;
  set_state_and_tell(update, SC_UPDATE_IDLE);
}

static bool is_idle_or_failed(const sc_update* update) {
  return update->state == SC_UPDATE_IDLE || update->state == SC_UPDATE_FAILED;
}

int32_t sc_update_begin_check(sc_update* update, ft_err* error) {
  if(is_idle_or_failed(update) == false) {
    return ft_fail(error, "the update is %s", state_name(update->state));
  }
  set_state_and_tell(update, SC_UPDATE_CHECKING);
  return 0;
}

static int32_t fail_check(sc_update* update) {
  update->has_available = false;
  set_state_and_tell(update, SC_UPDATE_FAILED);
  return -1;
}

int32_t sc_update_take_manifest(sc_update* update, const char* text,
                                uint32_t length) {
  const sc_update_config* config = &update->config;
  sc_update_manifest* available_parsed_in_place_not_on_the_stack =
    &update->available;
  if(update->state != SC_UPDATE_CHECKING) return -1;
  update->has_available = false;
  if(sc_update_parse_manifest(text, length,
                              available_parsed_in_place_not_on_the_stack,
                              &update->error) != 0) {
    return fail_check(update);
  }
  if(sc_update_check_signature(
       text, available_parsed_in_place_not_on_the_stack, config->sha256,
       config->verify, config->verify_context, config->compiled_in_public_key,
       &update->error) != 0) {
    return fail_check(update);
  }
  if(available_parsed_in_place_not_on_the_stack->channel != update->channel) {
    ft_fail(&update->error, "the manifest is for channel %s, not %s",
            sc_update_channel_name(
              available_parsed_in_place_not_on_the_stack->channel),
            sc_update_channel_name(update->channel));
    return fail_check(update);
  }
  if(available_parsed_in_place_not_on_the_stack->size_bytes >
     config->slot->sector_multiple_region_bytes) {
    ft_fail(
      &update->error, "the image (%lu bytes) does not fit the slot (%lu bytes)",
      (unsigned long)available_parsed_in_place_not_on_the_stack->size_bytes,
      (unsigned long)config->slot->sector_multiple_region_bytes);
    return fail_check(update);
  }
  if(update->channel == update->boot_channel) {
    update->has_available =
      available_parsed_in_place_not_on_the_stack->build > config->running_build;
  } else {
    update->has_available =
      strcmp(available_parsed_in_place_not_on_the_stack->version,
             config->running_version) != 0;
  }
  update->error.message[0] = 0;
  set_state_and_tell(update, SC_UPDATE_IDLE);
  return 0;
}

void sc_update_fail_check(sc_update* update, const char* reason) {
  if(update->state != SC_UPDATE_CHECKING) return;
  ft_fail(&update->error, "%s", reason);
  fail_check(update);
}

int32_t sc_update_set_channel(sc_update* update, sc_update_channel channel,
                              ft_err* error) {
  if(is_idle_or_failed(update) == false) {
    return ft_fail(error, "the update is %s", state_name(update->state));
  }
  update->channel = channel;
  update->has_available = false;
  update->error.message[0] = 0;
  set_state_and_tell(update, SC_UPDATE_IDLE);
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
    set_state_and_tell(update, SC_UPDATE_FAILED);
    return SC_UPDATE_INSTALL_FAILED;
  }
  update->error.message[0] = 0;
  set_state_and_tell(update, SC_UPDATE_DOWNLOADING);
  return SC_UPDATE_INSTALL_STARTED;
}

int32_t sc_update_add(sc_update* update, const uint8_t* data, uint32_t length) {
  if(update->state != SC_UPDATE_DOWNLOADING) return -1;
  if(sc_slot_add(&update->writer, data, length, &update->error) != 0) {
    set_state_and_tell(update, SC_UPDATE_FAILED);
    return -1;
  }
  tell_progress_at_each_whole_percent(update);
  return 0;
}

int32_t sc_update_finish(sc_update* update) {
  if(update->state != SC_UPDATE_DOWNLOADING) return -1;
  if(sc_slot_finish(&update->writer, &update->error) != 0) {
    set_state_and_tell(update, SC_UPDATE_FAILED);
    return -1;
  }
  set_state_and_tell(update, SC_UPDATE_VERIFYING);
  return 0;
}

sc_update_state sc_update_verify_step(sc_update* update) {
  if(update->state != SC_UPDATE_VERIFYING) return update->state;
  switch(sc_slot_read_back(&update->writer, SC_UPDATE_VERIFY_STEP_BYTES,
                           &update->error)) {
    case SC_SLOT_MORE:
      tell_progress_at_each_whole_percent(update);
      break;
    case SC_SLOT_DONE:
      set_state_and_tell(update, SC_UPDATE_READY);
      break;
    case SC_SLOT_FAILED:
      set_state_and_tell(update, SC_UPDATE_FAILED);
      break;
  }
  return update->state;
}

void sc_update_fail_download(sc_update* update, const char* reason) {
  if(update->state != SC_UPDATE_DOWNLOADING) return;
  sc_slot_abort(&update->writer);
  ft_fail(&update->error, "%s", reason);
  set_state_and_tell(update, SC_UPDATE_FAILED);
}

bool sc_update_may_restart(sc_update* update) {
  const sc_update_config* config = &update->config;
  if(update->state != SC_UPDATE_READY) return false;
  return config->is_busy(config->busy_context) == false;
}

typedef struct json_out {
  char* out;
  uint32_t capacity;
  uint32_t length;
  bool is_full;
} json_out;

static void put_bytes(json_out* json, const char* text, size_t length) {
  if(json->is_full) return;
  uint32_t room_before_the_nul = json->capacity - json->length - 1;
  if(length > room_before_the_nul) {
    json->is_full = true;
    return;
  }
  memcpy(json->out + json->length, text, length);
  json->length += (uint32_t)length;
  json->out[json->length] = 0;
}

static void put_text(json_out* json, const char* text) {
  put_bytes(json, text, strlen(text));
}

static void put_json_string(json_out* json, const char* text) {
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
      char escaped[6] = {'\\', 'u', '0', '0', HEX[byte >> 4], HEX[byte & 15]};
      put_bytes(json, escaped, 6);
    } else {
      put_bytes(json, at, 1);
    }
  }
  put_text(json, "\"");
}

static void put_number(json_out* json, uint32_t value) {
  char digits_lowest_first[UINT32_DECIMAL_DIGITS_MAX];
  uint32_t count = 0;
  do {
    digits_lowest_first[count++] = (char)('0' + value % 10);
    value /= 10;
  } while(value > 0);
  while(count > 0) put_bytes(json, &digits_lowest_first[--count], 1);
}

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
  put_json_string(&json, update->config.running_version);
  put_text(&json, ",\"current_build\":");
  put_number(&json, update->config.running_build);
  put_text(&json, ",\"channel\":");
  put_json_string(&json, sc_update_channel_name(update->channel));
  put_text(&json, ",\"available\":");
  if(update->has_available) {
    put_text(&json, "{\"version\":");
    put_json_string(&json, update->available.version);
    put_text(&json, ",\"build\":");
    put_number(&json, update->available.build);
    put_text(&json, ",\"size\":");
    put_number(&json, update->available.size_bytes);
    put_text(&json, ",\"changelog\":");
    put_json_string(&json, update->available.changelog);
    put_text(&json, "}");
  } else {
    put_text(&json, "null");
  }
  put_text(&json, ",\"state\":");
  put_json_string(&json, state_name(update->state));
  put_text(&json, ",\"progress\":");
  put_number(&json, progress_bytes(update));
  put_text(&json, ",\"error\":");
  if(update->state == SC_UPDATE_FAILED) {
    put_json_string(&json, update->error.message);
  } else {
    put_text(&json, "null");
  }
  put_text(&json, "}");
  if(json.is_full || json.length > INT32_MAX) return -1;
  return (int32_t)json.length;
}
