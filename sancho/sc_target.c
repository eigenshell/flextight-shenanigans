/* SPDX-License-Identifier: GPL-2.0-or-later */
/* target.txt and a PUT body (sc_target.h). The reasons name the key,
 * never the value: they reach the log and the page. */
#include "sc_target.h"

#include <stdio.h>
#include <string.h>

#include "sc_webdav.h"

/* a key at its longest, NUL included ("password") */
#define KEY_MAX 16

/* the words, in the enum's order */
static const char* const RESUME_WORDS[] = {"untested", "none", "content-range",
                                           "tus"};

const char* sc_target_resume_word(sc_resume_dialect resume) {
  switch(resume) {
    case SC_RESUME_UNTESTED:
      return "untested";
    case SC_RESUME_NONE:
      return "none";
    case SC_RESUME_CONTENT_RANGE:
      return "content-range";
    case SC_RESUME_TUS:
      return "tus";
  }
  return "untested";
}

/* The next "key=value\n" line from at: key and value cut out (value
 * points into text, value_length its bytes, the '\n' not counted). A
 * last line may end without '\n'. 1 a line, 0 the end, -1 a line
 * without '='. */
static int32_t read_line(const char* text, size_t length, size_t* at,
                         char key[KEY_MAX], const char** value,
                         size_t* value_length) {
  if(*at >= length) return 0;
  size_t start = *at, end = start;
  while(end < length && text[end] != '\n') end++;
  *at = end < length ? end + 1 : end;
  size_t equals = start;
  while(equals < end && text[equals] != '=') equals++;
  if(equals == end) return -1;
  size_t n = equals - start;
  if(n >= KEY_MAX) n = KEY_MAX - 1;
  memcpy(key, text + start, n);
  key[n] = 0;
  *value = text + equals + 1;
  *value_length = end - equals - 1;
  return 1;
}

static bool is_printable(const char* value, size_t length) {
  for(size_t i = 0; i < length; i++) {
    if(value[i] < ' ' || value[i] > '~') return false;
  }
  return true;
}

/* value into field (capacity bytes); -1 with reason when too long */
static int32_t copy_value(const char* key, const char* value, size_t length,
                          char* field, size_t capacity,
                          char reason[SC_REASON_MAX]) {
  if(length >= capacity) {
    snprintf(reason, SC_REASON_MAX, "%s: too long", key);
    return -1;
  }
  memcpy(field, value, length);
  field[length] = 0;
  return 0;
}

/* one line applied to target; is_file: resume may be set (target.txt),
 * not by a PUT. 0, or -1 with reason. */
static int32_t apply(sc_target* target, const char* key, const char* value,
                     size_t length, bool is_file, char reason[SC_REASON_MAX]) {
  if(strcmp(key, "url") == 0) {
    char url[SC_TARGET_URL_MAX];
    sc_url parsed;
    if(copy_value(key, value, length, url, sizeof url, reason) != 0) {
      return -1;
    }
    if(url[0] != 0 && sc_parse_url(url, &parsed, reason) != 0) {
      snprintf(reason, SC_REASON_MAX,
               "url: http(s)://host[:port]/path, printable, no spaces");
      return -1;
    }
    memcpy(target->url, url, sizeof url);
    return 0;
  }
  if(strcmp(key, "user") == 0) {
    if(is_printable(value, length) == false ||
       memchr(value, ':', length) != NULL) {
      snprintf(reason, SC_REASON_MAX, "user: printable, no ':'");
      return -1;
    }
    return copy_value(key, value, length, target->user, sizeof target->user,
                      reason);
  }
  if(strcmp(key, "password") == 0) {
    if(is_printable(value, length) == false) {
      snprintf(reason, SC_REASON_MAX, "password: printable");
      return -1;
    }
    return copy_value(key, value, length, target->password,
                      sizeof target->password, reason);
  }
  if(strcmp(key, "resume") == 0 && is_file == false) {
    snprintf(reason, SC_REASON_MAX, "resume: set by the Test only");
    return -1;
  }
  if(strcmp(key, "resume") == 0) {
    for(size_t i = 0; i < sizeof RESUME_WORDS / sizeof RESUME_WORDS[0]; i++) {
      if(strlen(RESUME_WORDS[i]) == length &&
         memcmp(RESUME_WORDS[i], value, length) == 0) {
        target->resume = (sc_resume_dialect)i;
        return 0;
      }
    }
    /* a dialect dropped since (x-update-range): the Test finds it again */
    if(strlen("x-update-range") == length &&
       memcmp("x-update-range", value, length) == 0) {
      target->resume = SC_RESUME_UNTESTED;
      return 0;
    }
    snprintf(reason, SC_REASON_MAX,
             "resume: untested|none|content-range|tus");
    return -1;
  }
  snprintf(reason, SC_REASON_MAX, "%s: not a target key", key);
  return -1;
}

/* every line of text applied to target; 0, or -1 with reason */
static int32_t apply_all(sc_target* target, const char* text, size_t length,
                         bool is_file, char reason[SC_REASON_MAX]) {
  size_t at = 0;
  char key[KEY_MAX];
  const char* value;
  size_t value_length;
  int32_t got;
  while((got = read_line(text, length, &at, key, &value, &value_length)) != 0) {
    if(got < 0) {
      snprintf(reason, SC_REASON_MAX, "a line without '='");
      return -1;
    }
    if(apply(target, key, value, value_length, is_file, reason) != 0) {
      return -1;
    }
  }
  return 0;
}

int32_t sc_target_parse(const char* text, size_t length, sc_target* target,
                        char reason[SC_REASON_MAX]) {
  memset(target, 0, sizeof *target);
  return apply_all(target, text, length, true, reason);
}

size_t sc_target_format(const sc_target* target, bool with_password, char* text,
                        size_t capacity) {
  const char* password = target->password;
  if(with_password == false) password = password[0] != 0 ? "set" : "unset";
  int n = snprintf(text, capacity, "url=%s\nuser=%s\npassword=%s\nresume=%s\n",
                   target->url, target->user, password,
                   sc_target_resume_word(target->resume));
  if(n < 0 || (size_t)n >= capacity) {
    if(capacity > 0) text[0] = 0;
    return 0;
  }
  return (size_t)n;
}

int32_t sc_target_merge(const sc_target* current, const char* body,
                        size_t length, sc_target* merged,
                        char reason[SC_REASON_MAX]) {
  *merged = *current;
  if(apply_all(merged, body, length, false, reason) != 0) return -1;
  bool is_moved = strcmp(merged->url, current->url) != 0 ||
                  strcmp(merged->user, current->user) != 0;
  if(is_moved) merged->resume = SC_RESUME_UNTESTED;
  return 0;
}

static bool is_id_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
}

bool sc_connection_id_ok(const char* id) {
  size_t length = strlen(id);
  if(length < 1 || length >= SC_CONNECTION_ID_MAX) return false;
  if(is_id_char(id[0]) == false || id[0] == '-') return false;
  for(size_t index = 1; index < length; index++) {
    if(is_id_char(id[index]) == false) return false;
  }
  return true;
}

/* the id rule's reason, for a value out of the path or a PUT body */
static int32_t refuse_id(char reason[SC_REASON_MAX]) {
  snprintf(reason, SC_REASON_MAX, "id: [a-z0-9-], 1..31, not starting '-'");
  return -1;
}

/* name into connection->name: display text, printable, 1..63 */
static int32_t set_name(sc_connection* connection, const char* value,
                        size_t length, char reason[SC_REASON_MAX]) {
  if(length < 1 ||
     length >= SC_CONNECTION_NAME_MAX ||
     is_printable(value, length) == false) {
    snprintf(reason, SC_REASON_MAX, "name: printable, 1..63");
    return -1;
  }
  memcpy(connection->name, value, length);
  connection->name[length] = 0;
  return 0;
}

/* one line applied to connection; conn is the path's, not a key */
static int32_t apply_connection(sc_connection* connection, const char* key,
                                const char* value, size_t length, bool is_file,
                                char reason[SC_REASON_MAX]) {
  if(strcmp(key, "conn") == 0) {
    snprintf(reason, SC_REASON_MAX, "conn: in the path");
    return -1;
  }
  if(strcmp(key, "name") == 0) {
    return set_name(connection, value, length, reason);
  }
  return apply(&connection->target, key, value, length, is_file, reason);
}

int32_t sc_connections_parse(const char* text, size_t length,
                             sc_connections* list, char reason[SC_REASON_MAX]) {
  size_t at = 0;
  char key[KEY_MAX];
  const char* value;
  size_t value_length;
  sc_connection* current = NULL;
  memset(list, 0, sizeof *list);
  for(;;) {
    /* the record's last '\n' is followed by the blank line's */
    while(at < length && text[at] == '\n') at++;
    if(at >= length) break;
    int32_t got = read_line(text, length, &at, key, &value, &value_length);
    if(got < 0) {
      snprintf(reason, SC_REASON_MAX, "a line without '='");
      return -1;
    }
    if(strcmp(key, "conn") == 0) {
      if(list->count >= SC_CONNECTIONS_MAX) {
        snprintf(reason, SC_REASON_MAX, "connections: full (8)");
        return -1;
      }
      if(value_length >= SC_CONNECTION_ID_MAX) return refuse_id(reason);
      current = &list->items[list->count];
      memset(current, 0, sizeof *current);
      memcpy(current->id, value, value_length);
      current->id[value_length] = 0;
      if(sc_connection_id_ok(current->id) == false) return refuse_id(reason);
      if(sc_connections_find(list, current->id) != NULL) {
        snprintf(reason, SC_REASON_MAX, "conn: duplicate");
        return -1;
      }
      list->count++;
      continue;
    }
    if(current == NULL) {
      snprintf(reason, SC_REASON_MAX, "%s: before conn", key);
      return -1;
    }
    if(apply_connection(current, key, value, value_length, true, reason) != 0) {
      return -1;
    }
  }
  for(uint32_t index = 0; index < list->count; index++) {
    if(list->items[index].name[0] == 0) {
      snprintf(reason, SC_REASON_MAX, "name: required");
      return -1;
    }
    if(list->items[index].target.url[0] == 0) {
      snprintf(reason, SC_REASON_MAX, "url: required");
      return -1;
    }
  }
  return 0;
}

size_t sc_connections_format(const sc_connections* list, bool with_password,
                             char* text, size_t capacity) {
  size_t length = 0;
  if(capacity > 0) text[0] = 0;
  for(uint32_t index = 0; index < list->count; index++) {
    const sc_connection* connection = &list->items[index];
    const char* password = connection->target.password;
    if(with_password == false) password = password[0] != 0 ? "set" : "unset";
    if(capacity <= length) {
      if(capacity > 0) text[0] = 0;
      return 0;
    }
    int written =
      snprintf(text + length, capacity - length,
               "conn=%s\nname=%s\nurl=%s\nuser=%s\npassword=%s\nresume=%s\n\n",
               connection->id, connection->name, connection->target.url,
               connection->target.user, password,
               sc_target_resume_word(connection->target.resume));
    if(written < 0 || (size_t)written >= capacity - length) {
      if(capacity > 0) text[0] = 0;
      return 0;
    }
    length += (size_t)written;
  }
  return length;
}

const sc_connection* sc_connections_find(const sc_connections* list,
                                         const char* id) {
  for(uint32_t index = 0; index < list->count; index++) {
    if(strcmp(list->items[index].id, id) == 0) return &list->items[index];
  }
  return NULL;
}

int32_t sc_connections_put(sc_connections* list, const char* id,
                           const char* body, size_t length,
                           char reason[SC_REASON_MAX]) {
  size_t at = 0;
  char key[KEY_MAX];
  const char* value;
  size_t value_length;
  sc_connection merged;
  const sc_connection* found;
  uint32_t index;
  if(sc_connection_id_ok(id) == false) return refuse_id(reason);
  found = sc_connections_find(list, id);
  if(found != NULL) {
    /* safe: found points into list->items */
    index = (uint32_t)(found - list->items);
    merged = *found;
  } else {
    if(list->count >= SC_CONNECTIONS_MAX) {
      snprintf(reason, SC_REASON_MAX, "connections: full (8)");
      return -1;
    }
    index = list->count;
    memset(&merged, 0, sizeof merged);
    snprintf(merged.id, sizeof merged.id, "%s", id);
  }
  for(;;) {
    /* skip the blank line a record's last '\n' leaves */
    while(at < length && body[at] == '\n') at++;
    if(at >= length) break;
    int32_t got = read_line(body, length, &at, key, &value, &value_length);
    if(got < 0) {
      snprintf(reason, SC_REASON_MAX, "a line without '='");
      return -1;
    }
    if(apply_connection(&merged, key, value, value_length, false, reason) !=
       0) {
      return -1;
    }
  }
  if(merged.name[0] == 0) {
    snprintf(reason, SC_REASON_MAX, "name: required");
    return -1;
  }
  if(merged.target.url[0] == 0) {
    snprintf(reason, SC_REASON_MAX, "url: required");
    return -1;
  }
  if(found != NULL && (strcmp(merged.target.url, found->target.url) != 0 ||
                       strcmp(merged.target.user, found->target.user) != 0)) {
    merged.target.resume = SC_RESUME_UNTESTED;
  }
  list->items[index] = merged;
  if(found == NULL) list->count++;
  return 0;
}

int32_t sc_connections_remove(sc_connections* list, const char* id) {
  const sc_connection* found = sc_connections_find(list, id);
  if(found == NULL) return -1;
  /* safe: found points into list->items */
  uint32_t index = (uint32_t)(found - list->items);
  for(uint32_t next = index + 1; next < list->count; next++) {
    list->items[next - 1] = list->items[next];
  }
  list->count--;
  memset(&list->items[list->count], 0, sizeof list->items[0]);
  return 0;
}
