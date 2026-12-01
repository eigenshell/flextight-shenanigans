/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef CLI_INTERNAL_H
#define CLI_INTERNAL_H

#include <stdint.h>

#include "ft_focus.h"
#include "ft_preview.h"
#include "sancho.h"
#include "sc_thread.h"

#define CLI_KEEP_TEMPLATE_VALUE (-1)

extern io_scanner_handle g_cli_scanner;
extern sc_atomic_flag g_ctrl_c_pressed;
#define FIRST_SCAN_HOLD_AFTER_POWER_UP_MS 35000
extern uint32_t g_first_scan_minimum_hold_ms;
int cli_parse_pos(const char* v);
int cli_parse_lamp(const char* v);
int cli_parse_hold(const char* seconds_text, uint32_t* hold_ms);

extern ft_lens g_lens;
void cli_save_faul(const char* path, const uint8_t* table, uint32_t length);
void cli_load_lens_from_focus_txt_or_built_in(void);

void cli_print_inquiry_answer(uint32_t candidate_index,
                              const uint8_t* inquiry_response,
                              int32_t inquiry_length);
void cli_print_message(void* context, sc_message_stream stream,
                       const char* text);
extern const sc_message_target g_cli_messages;

int cli_cmd_maint(int argc, char** argv);
int32_t cli_maint_peek(const uint8_t read_buffer_command[10],
                       uint8_t* zeroed_buffer, uint32_t length_bytes);

int cli_cmd_live(int argc, char** argv);

int cli_parse_probes(const char* text);
void cli_set_stall(int64_t image_line_or_negative, uint32_t milliseconds);
int64_t cli_run_hooks(int64_t line, uint32_t elapsed_ms);

int cli_cmd_inquiry(void);
int cli_cmd_poll(int n, int quiet);
int cli_send_win(const uint8_t* tmpl, const char* label);
int cli_cmd_win(void);
int cli_cmd_stop_as_flexcolor_ends_a_preview_twice_without_parking(void);
int cli_cmd_scanstop(void);
int cli_cmd_goto(long pos);
int cli_cmd_move(long delta, int steps);
int cli_read_pages(int print_first_bytes);
int cli_cmd_grab(long blocks, uint16_t blklen, const char* out);
int cli_cmd_getwin(void);

extern const char* g_microcode_path_or_null;
int cli_cmd_upload(const char* file);
int cli_auto_upload(void);

extern long g_ccd, g_optic;
extern int g_lamp;
int cli_are_positions_ok(long a, long b);
int cli_cmd_crop(int argc, char** argv);
int cli_scan_args(int argc, char** argv);

#endif
