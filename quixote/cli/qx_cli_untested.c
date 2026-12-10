/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_untested.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_ON_THE_REAL_SCANNER_ISSUE 258

typedef struct gated_feature {
  const char* name;
  const char* shown;
  uint32_t issue;
} gated_feature;

static const gated_feature gated_until_tested_on_a_scanner[] = {
  {"probe-focus", "--probe-focus", TEST_ON_THE_REAL_SCANNER_ISSUE},
  {"window", "--window", TEST_ON_THE_REAL_SCANNER_ISSUE},
  {"microcode-send", "microcode send", TEST_ON_THE_REAL_SCANNER_ISSUE},
  {"setup-wifi", "setup wifi", TEST_ON_THE_REAL_SCANNER_ISSUE},
  {"focusmap-put", "focusmap put", TEST_ON_THE_REAL_SCANNER_ISSUE},
};

static const gated_feature* gated_feature_or_null(const char* name) {
  size_t count = sizeof gated_until_tested_on_a_scanner /
                 sizeof gated_until_tested_on_a_scanner[0];
  for(size_t at = 0; at < count; at++) {
    const gated_feature* gated = &gated_until_tested_on_a_scanner[at];
    if(strcmp(gated->name, name) == 0) return gated;
  }
  return NULL;
}

static bool is_named_in_the_comma_list(const char* list_or_null,
                                       const char* name) {
  if(list_or_null == NULL) return false;
  size_t name_length = strlen(name);
  const char* at = list_or_null;
  while(true) {
    size_t length = strcspn(at, ",");
    if(length == name_length && strncmp(at, name, length) == 0) return true;
    if(at[length] == '\0') return false;
    at += length + 1;
  }
}

bool qx_cli_untested_may_run(const char* feature) {
  const gated_feature* gated = gated_feature_or_null(feature);
  if(gated == NULL) return true;
  if(is_named_in_the_comma_list(getenv(QX_CLI_UNTESTED_VARIABLE),
                                gated->name)) {
    fprintf(
      stderr,
      "qx: running %s, not yet tested on a scanner (" QX_CLI_UNTESTED_VARIABLE
      "=%s): see #%u\n",
      gated->shown, gated->name, (unsigned)gated->issue);
    return true;
  }
  fprintf(stderr, "qx: %s is not yet tested on a scanner: see #%u\n",
          gated->shown, (unsigned)gated->issue);
  return false;
}
