/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ft's own shared state and helpers across its files (not an API).
 * Every global has one owner file (named per line); others see it here. */
#ifndef CLI_INTERNAL_H
#define CLI_INTERNAL_H

#include <stdint.h>

#include "ft_detect.h"
#include "ft_focus.h"
#include "ft_job.h"
#include "ft_job_window.h"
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

/* strip_png.c */
int cli_write_strip_png(const char* path, const float* t, int lines, int px,
                        const ft_axes* ax, const ft_job* j);

/* load.c */
extern ft_lens g_lens;
void cli_save_faul(const char* path, const uint8_t* table, uint32_t length);
void* cli_load_file(const char* path, long* size);
long cli_meta_long(const char* scan, const char* key);
float* cli_load_corrected(const char* scan, int px, int bin, int x,
                          int* lines_out);
float* cli_load_preview_ds(const char* scan, int px, int bin, int x, int f,
                           int* lines_out, int* px_out);
void cli_load_lens(void);
int cli_save_job(const char* path, const ft_job* j);

/* report.c */
extern int g_progress, g_pg_track, g_pg_refused;
extern long g_pg_crops;
extern int g_pg_frame;
void cli_print_inquiry_answer(uint32_t candidate_index,
                              const uint8_t* inquiry_response,
                              int32_t inquiry_length);
void cli_print_message(sc_message_stream stream, const char* text);
void cli_pg_begin(ft_progress_kind kind, int n);
void cli_pg_unit(ft_progress_kind kind, int i, int label);
void cli_pg_lines(long k, long total);
void cli_pg_focus(long k, long off);
void cli_pg_sharp(long off, double s);
void cli_pg_focused(long off, ft_progress_how how);
void cli_pg_file(const char* path);
void cli_pg_end(ft_progress_status s);
void cli_print_options(const ft_job* j);
const char* cli_type_name(ft_frame_type t);
void cli_print_job(const ft_job* j);
void cli_warn_job(const ft_job* j, const char* path);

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
/* One synthesized crop. ccd/optic >= 0: use them (after the safety check);
 * otherwise the focus curve for ppi x bin with focus_offset added to the
 * CCD and the lens (tandem), or to the CCD alone with ccd_only. Returns 0 ok,
 * CROP_REFUSED when a check refused the request before anything was sent, 1
 * when the scan failed. */
#define CROP_REFUSED 2
int cli_crop_check(const ft_crop_request* r, long* ccd_out, long* optic_out);
int cli_synth_scan(const char* name, const char* what, double ppi, long bin,
                   long x_out, long y_line, long px, long lines, long ccd,
                   long optic, long keep, uint32_t hold, const char* out);
int cli_crop_scan(const ft_crop_request* r);
int cli_preview_scan(const ft_preview* m, long keep, uint32_t hold,
                     const char* out);
int cli_cmd_crop(int argc, char** argv);
int cli_scan_args(int argc, char** argv);

/* run_focus.c */
#define FB_FRAME_SAMPLES 9 /* frames and scan --job per-frame focus */
#define FB_NO_PEAK FT_FOCUS_NO_PEAK

#define FOCUS_N 5 /* crops in the first bracket */
#define CROP_S 12 /* rough seconds per focus crop */
extern int g_focus_bin;
int cli_focus_bracket(double ppi, double xc, double yc, double w,
                      int64_t centre, long step, int n, int max_samples,
                      int ccd_only, int64_t* best);
int cli_focus_point(const float* t, int lines, int px, const ft_axes* ax,
                    double ppi, const ft_job_frame* fr, int64_t* off);
int cli_focus_check(const float* t, int lines, int px, const ft_axes* ax,
                    double ppi, ft_job* j);
int cli_share_focus(const ft_job* j, int g, const ft_crop_request* q,
                    int64_t centre, int n, int64_t* off);
int cli_cmd_calibrate_focus(int argc, char** argv);

/* run_detail.c */
extern struct detail_run* g_detail;
void cli_write_crop(const char* out, const ft_job* j, const ft_job_frame* fr,
                    long off);
int cli_detail_put(const uint8_t* p, uint32_t n);
int cli_detail_start(const char* out);
int cli_detail_plan(const float* t, int lines, int px, const ft_axes* ax,
                    double ppi, const char* select, ft_job* j);
int cli_scan_detail(ft_job* j, const char* path, const char* jobbase,
                    const ft_holder* h);

/* run_share.c */
int cli_plan_share(ft_job* j, const ft_holder* h, double share, int hf,
                   const char* select);
int cli_scan_share(ft_job* j, const char* path, const char* jobbase,
                   const ft_holder* h);

/* cmd_job.c */
int cli_cmd_frames(int argc, char** argv);
int cli_cmd_scanjob(int argc, char** argv);

#endif
