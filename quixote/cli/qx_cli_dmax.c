/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qx_cli_dmax.h"

#include <stdio.h>
#include <string.h>

#include "qx_cli_command.h"
#include "qx_cli_engine.h"
#include "qx_json.h"

#define HTTP_OK 200
#define DMAX_PATH "/api/dmax.txt"
#define DATE_BYTES 16

static void put_the_table(qx_cli_client* client, const char* token,
                          const qx_json* put) {
  ft_err error = {""};
  qx_cli_reply reply;
  if(qx_cli_client_send(client, "PUT", DMAX_PATH, token, put->string, &reply,
                        &error) != QX_CLI_EXCHANGED) {
    fprintf(stderr, "qx: Dmax not kept: %s\n", error.message);
    return;
  }
  if(reply.status_code != HTTP_OK) {
    fprintf(stderr, "qx: Dmax not kept: %d %.*s\n", reply.status_code,
            (int)reply.body_length, reply.body);
  }
  qx_cli_reply_free(&reply);
}

void qx_cli_dmax_measure_fresh(qx_cli_client* client, const char* token,
                               ftw* engine, const qx_cli_parts* parts,
                               const qx_cli_part* part, const char* strip) {
  const qx_cli_part* calibrated = qx_cli_parts_calibration_of(parts, part);
  int32_t clock[QX_CLI_ENGINE_CLOCK_PARTS];
  qx_cli_engine_local_clock(clock);
  char date[DATE_BYTES];
  snprintf(date, sizeof date, "%04d-%02d-%02d", (int)clock[0], (int)clock[1],
           (int)clock[2]);
  const char* head = part->header != NULL ? part->header : "";
  ft_err error = {""};
  qx_json* fresh = qx_cli_engine_json_answer(
    engine,
    ftw_dmax_fresh(engine, calibrated->cal, calibrated->cal_length, head,
                   strlen(head), (double)ftw_preview_px(), date, strlen(date),
                   strip),
    "Dmax", &error);
  const qx_json* put = qx_json_get(fresh, "put");
  if(put != NULL && put->type == QX_JSON_STRING) {
    put_the_table(client, token, put);
  } else {
    const char* why =
      fresh != NULL ? qx_cli_text_member_or_empty(fresh, "why") : error.message;
    bool has_nothing_to_measure = why[0] == 0;
    if(has_nothing_to_measure == false)
      fprintf(stderr, "qx: Dmax not measured: %s\n", why);
  }
  qx_json_free(fresh);
}
