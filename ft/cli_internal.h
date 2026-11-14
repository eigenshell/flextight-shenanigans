/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft's own shared state and helpers across its files (not an API).
 * Every global has one owner file (named per line); others see it here. */
#ifndef CLI_INTERNAL_H
#define CLI_INTERNAL_H

#include <stdint.h>

#include "ft_focus.h"
#include "ft_preview.h"
#include "ft_progress.h"
#include "sancho.h"

/* Lens and CCD positions (BE u32, motor steps; 2026-10-12 sweep): moving
 * either one changes magnification and focus, and with them the white
 * level (fewer CCD pixels per mm of film collect more light). Neither is an
 * exposure: the same pair gives the same white level at 1000-6300 ppi,
 * whatever the line rate. FlexColor sends one pair per optical scale,
 * ppi x bin = CCD pixels per inch of film:
 *   6300  254935 / 1004246   preview (session 4: 254123 / 1004988)
 *   6000  280943 /  997296   1000 and 2000 ppi crops (square pixels)
 *   3780  438790 /  911050   3f
 *   3600  440113 /  895204   idle and exit descriptors
 * and 1020000 / 1021000 in session 4. The two seem to share a rail: the
 * CCD stays below the lens (see cli_parse_pos). The limits are
 * FT_CCD_MIN_STEPS.. FT_LENS_MAX_STEPS in libft/core/ft_focus.h. */
#define F_CCD 56
#define F_OPTIC 60
typedef char F_CCD_is_libft[F_CCD == FT_DESCRIPTOR_CCD_OFFSET &&
                                F_OPTIC == FT_DESCRIPTOR_LENS_OFFSET
                              ? 1
                              : -1];

/* main.c */
extern volatile int g_abort;
/* the first scan's minimum hold (ms) after an automatic microcode
 * upload: the lamp is cold (see g_first_hold) */
#define FIRST_HOLD_COLD 35000
extern uint32_t g_first_hold;
int cli_parse_pos(const char* v);
int cli_parse_lamp(const char* v);
int cli_parse_hold(const char* v, uint32_t* ms);

/* load.c */
extern ft_lens g_lens;
void cli_save_faul(const char* path, const uint8_t* table, uint32_t length);
void cli_load_lens(void);

/* report.c */
extern int g_progress;
void cli_print_inquiry_answer(uint32_t candidate_index,
                              const uint8_t* inquiry_response,
                              int32_t inquiry_length);
void cli_print_message(sc_message_stream stream, const char* text);
void cli_pg_begin(ft_progress_kind kind, int n);
void cli_pg_end(ft_progress_status s);

/* cmd_maint.c */
int cli_cmd_maint(int argc, char** argv);

/* cmd_scanner.c */
int cli_cmd_inquiry(void);
int cli_cmd_poll(int n, int quiet);
int cli_send_win(const uint8_t* tmpl, const char* label);
int cli_cmd_win(void);
int cli_cmd_stop(void);
int cli_cmd_scanstop(void);
int cli_cmd_goto(long pos);
int cli_cmd_move(long delta, int steps);
int cli_read_pages(int verbose);
int cli_cmd_live(int argc, char** argv);
int cli_cmd_grab(long blocks, uint16_t blklen, const char* out);
int cli_cmd_getwin(void);

/* microcode.c: --microcode PATH (NULL: beside the program, then the
 * current directory) */
extern const char* g_microcode;
int cli_cmd_upload(const char* file);
int cli_auto_upload(void);

/* run_scan.c */
extern long g_ccd, g_optic;
extern int g_lamp;
int cli_pos_ok(long a, long b);
int cli_cmd_crop(int argc, char** argv);
int cli_scan_args(int argc, char** argv);

#endif
