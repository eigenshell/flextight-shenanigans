/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "sc_portal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "ft.h"
#include "sc_api.h"
#include "sc_api_reply.h"
#include "sc_app.h"
#include "sc_conn.h"
#include "sc_http.h"
#include "sc_setup.h"

#define NO_AP_ADDRESS 0u
#define BAD_REDIRECT_CODE 400
#define IS_THE_PORT_KEPT false

typedef char setup_body_fits_uint32_t[SC_SETUP_BODY_MAX <= UINT32_MAX ? 1 : -1];

static sc_portal_config g_portal;

static bool is_for_the_portal(const sc_conn_request* request) {
  return g_portal.setup_or_null != NULL &&
         g_portal.ap_ipv4_network_order_or_zero != NO_AP_ADDRESS &&
         request->local_ipv4_network_order ==
           g_portal.ap_ipv4_network_order_or_zero;
}

static const char* host_or_empty(const sc_http_request* head) {
  return head->host != NULL ? head->host : "";
}

static uint32_t length_of_a_body_within_the_setup_limit(size_t length) {
  return (uint32_t)length;
}

static void answer_from_setup(const sc_conn_request* request,
                              sc_api_reply* reply) {
  const sc_http_request* head = request->head;
  const char* body_or_null = request->body_length > 0 ? request->body : NULL;
  sc_setup_reply answer;
  sc_setup_handle(g_portal.setup_or_null, head->method, host_or_empty(head),
                  head->raw_target, body_or_null,
                  length_of_a_body_within_the_setup_limit(request->body_length),
                  &answer);
  sc_portal_reply_from_setup(reply, &answer);
}

static void redirect_to_https_without_the_port(const sc_conn_request* request,
                                               sc_api_reply* reply) {
  char location[SC_PORTAL_REDIRECT_LOCATION_MAX_BYTES];
  const sc_http_request* head = request->head;
  ft_err error;
  if(sc_app_redirect_location(location, sizeof location, host_or_empty(head),
                              head->raw_target, IS_THE_PORT_KEPT,
                              &error) != 0) {
    sc_api_reply_error(reply, BAD_REDIRECT_CODE, error.message);
    return;
  }
  sc_api_reply_redirect(reply, location);
}

static sc_api_route_result route(void* context, const sc_conn_request* request,
                                 sc_api_reply* reply) {
  (void)context;
  if(is_for_the_portal(request)) {
    answer_from_setup(request, reply);
  } else {
    redirect_to_https_without_the_port(request, reply);
  }
  reply->head.cache = SC_SETUP_REPLY_CACHE_CONTROL;
  reply->head.is_keep_alive = false;
  return SC_API_REPLIED;
}

static int refuse_a_body_over_the_setup_limit(const char* path,
                                              uint64_t length_bytes) {
  (void)path;
  return length_bytes > SC_SETUP_BODY_MAX ? SC_PORTAL_BODY_TOO_LONG_CODE : 0;
}

static char* take_body_memory(void* context, size_t length_without_nul) {
  (void)context;
  return malloc(length_without_nul + 1);
}

static void give_body_memory(void* context, char* body) {
  (void)context;
  free(body);
}

static const sc_conn_config g_conn = {
  .route = route,
  .body_refusal_status_or_0 = refuse_a_body_over_the_setup_limit,
  .body_refusal_message_or_null = SC_PORTAL_BODY_TOO_LONG_MESSAGE,
  .take_body_memory_or_null = take_body_memory,
  .give_body_memory = give_body_memory,
  .idle_close_ms = SC_PORTAL_IDLE_CLOSE_MS,
  .exchange_max_ms_or_0 = SC_PORTAL_EXCHANGE_MAX_MS,
};

void sc_portal_set(const sc_portal_config* config) { g_portal = *config; }

const sc_conn_config* sc_portal_conn_config(void) { return &g_conn; }

static const void* body_or_nothing(const sc_setup_reply* setup_reply) {
  if(setup_reply->body == NULL) return "";
  return setup_reply->body;
}

static uint32_t body_length_or_zero(const sc_setup_reply* setup_reply) {
  if(setup_reply->body == NULL) return 0;
  return setup_reply->body_length;
}

void sc_portal_reply_from_setup(sc_api_reply* reply,
                                const sc_setup_reply* setup_reply) {
  sc_api_reply_borrowed(reply, setup_reply->status, setup_reply->content_type,
                        SC_SETUP_REPLY_CACHE_CONTROL,
                        body_or_nothing(setup_reply),
                        body_length_or_zero(setup_reply));
  reply->head.encoding = setup_reply->content_encoding;
  reply->head.location = setup_reply->location;
  reply->head.is_keep_alive = false;
}
