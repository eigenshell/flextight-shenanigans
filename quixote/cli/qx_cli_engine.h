/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_CLI_ENGINE_H
#define QX_CLI_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#include "ft.h"
#include "ftweb.h"
#include "qx_json.h"
#include "qx_text.h"

#define QX_CLI_ENGINE_CLOCK_PARTS 6

typedef int qx_cli_engine_call(ftw* engine, const char* call, size_t call_n,
                               const char* text, size_t n);

char* qx_cli_engine_text_or_null(const ftw* engine);

qx_json* qx_cli_engine_json_or_null(const ftw* engine);

qx_json* qx_cli_engine_ask(ftw* engine, qx_cli_engine_call* call,
                           const char* name, qx_write_function* write,
                           const void* context, ft_err* error);

qx_json* qx_cli_engine_rule(ftw* engine, const char* name,
                            qx_write_function* write, const void* context,
                            ft_err* error);

qx_json* qx_cli_engine_writer(ftw* engine, const char* name,
                              qx_write_function* write, const void* context,
                              ft_err* error);

qx_json* qx_cli_engine_queue(ftw* engine, const char* name,
                             qx_write_function* write, const void* context,
                             ft_err* error);

qx_json* qx_cli_engine_library(ftw* engine, const char* name,
                               qx_write_function* write, const void* context,
                               ft_err* error);

qx_json* qx_cli_engine_print_rule(ftw* engine, const char* name,
                                  qx_write_function* write, const void* context,
                                  ft_err* error);

int32_t qx_cli_engine_library_size(ftw* engine, const char* key, uint32_t* size,
                                   ft_err* error);

int32_t qx_cli_engine_write_text(const void* text, ft_text_buffer* buffer,
                                 ft_err* error);

qx_json* qx_cli_engine_json_answer(ftw* engine, int status, const char* what,
                                   ft_err* error);

int32_t qx_cli_engine_open_print(ftw* engine, const char* scan_json,
                                 ft_err* error);

int32_t qx_cli_engine_write_missing_texts_as_empty(const qx_json* value,
                                                   const char* const* keys,
                                                   size_t key_count,
                                                   ft_text_buffer* buffer,
                                                   ft_err* error);

void qx_cli_engine_local_clock(int32_t clock[QX_CLI_ENGINE_CLOCK_PARTS]);

#endif
