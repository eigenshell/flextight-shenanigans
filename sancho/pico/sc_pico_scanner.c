/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_pico_scanner.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sancho.h"
#include "sc_microcode.h"
#include "sc_queue.h"
#include "sc_scanner.h"

static sc_scanner_config g_scanner_config;

int32_t sc_pico_scanner_start(const sc_microcode_config* microcode,
                              sc_message_target message, sc_queue* queue,
                              const sc_queue_config* queue_config) {
  sc_microcode_init(microcode);
  memset(&g_scanner_config, 0, sizeof g_scanner_config);
  g_scanner_config.message = message;
  g_scanner_config.image = sc_microcode_image();
  g_scanner_config.watcher = sc_microcode_watcher();
  sc_scanner_init(&g_scanner_config);
  sc_queue_config config_with_scanner = *queue_config;
  config_with_scanner.scanner = sc_scanner_for_queue();
  sc_queue_init(queue, &config_with_scanner);
  if(sc_scanner_post_first_open(queue) == false)
    printf("cannot post the scanner's first open\n");
  return sc_queue_start(queue);
}
