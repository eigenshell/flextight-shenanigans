/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftweb: the web page's engine (ftweb.wasm). Everything the page does
 * with pixels and files is here, in C on libft's browser tier; the page's
 * JS only moves bytes between the box (GET/PUT), this engine and the DOM.
 *
 * One strip at a time (one ftw): its strip.job and strip.print, and the
 * share frames cut from its window scans. Cutting and printing go
 * through the same libft calls as ftdev cut + ftdev print --roll
 * (ft_share_cut, ft_print_share_frame), and each frame is kept as the
 * DNG would keep it (16-bit samples, ppi and noise profile as stored,
 * the sidecar through its text), so the JPEG bytes are the CLI's
 * (tests/test_ftweb.py).
 *
 * Calls return 0 (or a count) or -1 with ftw_error() set. Results that
 * are bytes (JSON, file texts, JPEG, zip) go to the out buffer:
 * ftw_out() / ftw_out_len(), valid until the next call that fills it. */
#ifndef FTWEB_H
#define FTWEB_H
#include <stddef.h>

typedef struct ftw ftw;

ftw* ftw_new(void);
void ftw_free(ftw* w);
const char* ftw_error(const ftw* w);
const unsigned char* ftw_out(const ftw* w);
size_t ftw_out_len(const ftw* w);
/* the last print text (ftw_jpeg): the JPEG's .txt and comment */
const char* ftw_text(const ftw* w);

/* the compiled-in emulsions -> out: [{"id","name","mode"}...] */
int ftw_emulsions(ftw* w);

/* the landing page's resolutions, one per ppi[i] -> out: [{"ppi","mp",
 * "px","dmax"}]: mp = a 36x24 frame's megapixels (one decimal), px = its
 * long side (the planner's target, FT_SHARE_FULL_FRAME_LONG_MM), dmax = libft's
 * rough per-read Dmax (R) estimate (ft_estimate_dmax on today's optics
 * limits: FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI, ft_lens_default) to one decimal,
 * or null where it has none (the page shows #N/A). -1 for a ppi no bin reaches.
 */
int ftw_resolutions(ftw* w, const double* ppi, int n);
/* the holders -> out: [{"name","label","frames"}] */
int ftw_holders(ftw* w);

/* the planner's focus fit: the box's focus.txt (default: libft's
 * built-in curve, ft_lens_default) */
int ftw_lens(ftw* w, const char* text, size_t n);
/* the 95 % depth of field in tandem focus steps at an optical scale
 * (ppi x bin) and bin, on that lens (ft_estimate_depth_of_field95) */
double ftw_dof95(const ftw* w, double scale, int bin);

/* strip.job. ftw_job_load: the preview's job (strip.preview.job, every
 * frame as detected), the base every plan starts from (the planner
 * excludes frames). ftw_plan_load: the job as planned on the box
 * (strip.job: sizes, windows, done). ftw_plan: re-plan the base with a
 * size per frame (px[i] for its i-th frame: 0 skip, FT_SHARE_4MP_PIXELS,
 * FT_SHARE_6MP_PIXELS, ...); the number of windows. ftw_job_text: the planned
 * job's text (else the base's) -> out. ftw_job_json -> out: {"film":
 * "neg|slide","holder","windows","frames":[{"n","type","low","x","y",
 * "w","h","px","ppi","group","done","dof"}]}: the base's frames, their
 * boxes in the preview image's pixels (strip.png; x = the "x=" line of
 * the preview's strip.raw.txt, NULL/0: the standard preview's),
 * px/ppi/group/done from the plan (0/0/0/false without one), dof:
 * ftw_dof95 at the planned frame's ppi and bin (0 unplanned). */
int ftw_job_load(ftw* w, const char* text, size_t n);
int ftw_plan_load(ftw* w, const char* text, size_t n);
int ftw_plan(ftw* w, const double* px, int n);
int ftw_job_text(ftw* w);
int ftw_job_json(ftw* w, const char* preview_txt, size_t n);
/* a crop: frame's box in the preview image's pixels (as ftw_job_json
 * gives it: x along, y across, w, h; preview_txt as there) becomes the
 * base job's window, checked as the box checks jobs (inside the holder).
 * -> out: the base job's text (strip.preview.job). The plan is not
 * rerun: call ftw_plan. */
int ftw_frame_box(ftw* w, int frame, const double* box, const char* preview_txt,
                  size_t n);

/* strip.print: load (or start one: ftw_print_new), change the emulsion
 * (frames whose clicks it does not take go back to auto; their count),
 * read and set one frame's clicks (cmyd[4]) and turn (degrees clockwise:
 * 0 90 180 270; ftw_print_rotation returns it), and write (-> out, the
 * file text). ftw_print_emulsion -> out: the emulsion's id. The turn
 * applies to ftw_display, ftw_jpeg and ftw_zip. */
int ftw_print_load(ftw* w, const char* text, size_t n);
int ftw_print_new(ftw* w, const char* emulsion);
int ftw_print_emulsion(ftw* w, const char* emulsion);
int ftw_print_get(ftw* w, int frame, int* cmyd);
int ftw_print_clicks(ftw* w, int frame, int c, int m, int y, int d);
int ftw_print_rotate(ftw* w, int frame, int deg);
int ftw_print_rotation(ftw* w, int frame);
/* a frame's name, its files' name without extension ("" = none: the
 * zip's <base>_frameNN): ftw_print_name -> out; ftw_print_set_name (""
 * clears; file-safe characters only). The zip names frames by it. */
int ftw_print_name(ftw* w, int frame);
int ftw_print_set_name(ftw* w, int frame, const char* name);
int ftw_print_text(ftw* w);

/* one window scan (ft scan --job): its raw lines, the .cal, the .faul
 * (NULL/0: none), the .txt and a defects file (NULL/0: none) -> its
 * frames, cut, replacing frames of the same number. Returns the number
 * of frames cut; out: JSON {"detect_ok","noise_note","frames":[{"frame",
 * "estimated","shift_mm","w","h"}]}. */
int ftw_cut(ftw* w, const unsigned short* raw, size_t raw_n,
            const unsigned short* cal, size_t cal_n, const char* faul,
            size_t faul_n, const char* meta, size_t meta_n, const char* defects,
            size_t defects_n);
/* the landed frames' numbers, ascending, into frames (cap); the count */
int ftw_frames(const ftw* w, int* frames, int cap);

/* each landed frame's colour balance, measured from the frame alone
 * (per-frame balance: ftdev print --roll on that one frame, its own
 * film base): rerun as frames land. -> out: notes, one per line (the
 * "[frame N] not in the job" warning, estimated base) */
int ftw_measure(ftw* w);
/* one frame's share JPEG (-> out) and its text (ftw_text) with its
 * clicks from strip.print */
int ftw_jpeg(ftw* w, int frame);
/* the screen copy: the frame printed at long_edge px (never up), sRGB,
 * no NR or sharpening -> out: RGBA rows; *pw x *ph */
int ftw_display(ftw* w, int frame, int long_edge, int* pw, int* ph);
/* the preview (strip.raw, .cal, .faul or NULL/0, strip.raw.txt: a
 * standard 525 ppi preview) with the preview's job (ftw_job_load): each
 * frame's box cut as a share frame is (x along). Returns the number of
 * frames; replaces any earlier preview. ftw_preview_display: one of them
 * printed with strip.print's emulsion, its own balance (per-frame, as
 * the share prints it), the job's film base, no clicks and no turn, at most
 * long_edge px -> out: RGBA rows; *pw x *ph. */
int ftw_preview_load(ftw* w, const unsigned short* raw, size_t raw_n,
                     const unsigned short* cal, size_t cal_n, const char* faul,
                     size_t faul_n, const char* meta, size_t meta_n);
int ftw_preview_display(ftw* w, int frame, int long_edge, int* pw, int* ph);
/* the same with strip.print's clicks and turn: the review's view of a
 * frame before it is scanned */
int ftw_preview_print(ftw* w, int frame, int long_edge, int* pw, int* ph);
/* the standard preview's px per line (strip.raw's lines while it scans) */
int ftw_preview_px(void);
/* the live bar while the preview scans. ftw_live_begin: strip.raw.cal
 * (written before the raw; bytes as ftw_preview_load's) and the px per
 * line: its dark and white lines, told apart by their level
 * (ft_split_calibration). ftw_live_rows: whole raw lines (px x 3 samples
 * each, as strip.raw holds them) -> out: RGBA rows, one per line; the
 * line count. The film as scanned (a negative stays a negative): per
 * column (raw - dark) / (white - dark), clamped, gamma 1/2.2; the same
 * whatever the chunking. ftw_strip_print: once the stream has its rows
 * (ftw_stream_*), the whole strip printed with strip.print's emulsion and
 * the strip's own balance: measured over every row the stream has so far
 * (the frames and the gaps between, never one frame's crop; measured
 * again as more come), the job's film base else estimated from it, no
 * clicks, no turn; at most long_edge px along -> out: RGBA rows, across
 * the strip (*pw x *ph); returns the stream's rows they stand for. */
int ftw_live_begin(ftw* w, const unsigned short* cal, size_t cal_n, int px);
int ftw_live_rows(ftw* w, const unsigned short* raw, size_t n, int px);
int ftw_strip_print(ftw* w, int long_edge, int* pw, int* ph);
/* the streamed preview: frames found as the preview arrives.
 * ftw_stream_begin: strip.raw.cal (written before the raw), .faul
 * (NULL/0: none), strip.raw.txt (a standard preview) and the film (slide
 * 1, else negative), sizes in bytes as ftw_preview_load's; starts an
 * empty base job (the stream's frames,
 * holder 24x217) and drops any earlier preview. ftw_stream_feed: the
 * next whole raw lines (n bytes), as the live bar reads them:
 * calibrated (develop's stages, line by line), kept and fed to the
 * streaming detector (ft_stream_detect.h); every frame it seals joins
 * the base job and the preview (ftw_preview_print, its own balance).
 * ftw_stream_end: the strip ended: the open run sealed too. Both return
 * the frames newly sealed, out: {"lines","grid","frames":[...]} with
 * ftw_job_json's frame objects; "grid": some frame came from the holder
 * grid (no gap seen). The same frames whatever the chunking.
 * ftw_stream_windows: the windows of a job the page wrote (its crops)
 * onto the stream's frames of the same number; the frames moved. */
int ftw_stream_begin(ftw* w, const unsigned short* cal, size_t cal_n,
                     const char* faul, size_t faul_n, const char* meta,
                     size_t meta_n, int slide);
int ftw_stream_feed(ftw* w, const unsigned short* raw, size_t n);
int ftw_stream_end(ftw* w);
int ftw_stream_windows(ftw* w, const char* text, size_t n);
/* every landed frame's JPEG and text, <base>_frameNN.jpg(.txt), in a
 * store-only zip -> out */
int ftw_zip(ftw* w, const char* base);

/* ------------------------------------------------------------ queue */

/* The plan's windows (ftw_plan or ftw_plan_load: every group with an
 * included frame not yet done) as the scanner queue's tasks, in the JSON
 * ftwebd's POST /api/tasks takes: window in integer micrometres (the mm
 * rounded here, once), ppi an integer, the group's bin, its frames, a
 * name stable for the same window ("w<frames>_h<hash>": the frames, then
 * FNV-1a 32 of the window's numbers), then "wait". kind: "share" or
 * "archive". focus, focus_n: strip.focus ("offset = N", "scale = S",
 * "when = ...": the strip's last measured offset; NULL/0: none). The
 * focus (spec 2026-11-14): when the holder (ftw_focusmap_use, required)
 * has a map cell at the window's bucket, the map's rule: the cell at the
 * window's centre block; the strip's first window, unchecked, a 3-crop
 * check around it; an empty or suspect cell the bow fill (fill on) or a
 * 5-crop sweep on a 1 mm band in the centre block. Otherwise
 * cli_scan_share's rule: the saved offset when the window's
 * scale (ppi x bin) is at most FT_SHARE_FOCUS_RECHECK x the saved one; a
 * 3-crop sweep centred on it when above; a 5-crop sweep centred on the
 * curve when none is saved (ft_get_share_focus_step apart, inside
 * +-FT_BRACKET_MAX_STEPS or the sweep's own span) on a 1 mm band at the
 * group's first frame that leaves FT_FOCUS_W_MIN_MM across.
 * -> out: [{"task":{...},"keys":"<share keys>","scale","step","n","source"
 * (map|fill|check|sweep|strip),"bucket","block","crop_block","curl" (the
 * spread of measured cells in the window when over DOF95/2, else 0),
 * "cell" (check), "scan" (the offset scanned at, not for a sweep)}] with
 * "none":"<why>" instead of "task" for a window no focus can be planned
 * for; the window count. keys: what ft scan --job appended to a
 * window's .txt (ft_write_share_metadata): ftw_cut needs them. */
int ftw_tasks(ftw* w, const char* strip, const char* kind, const char* focus,
              size_t focus_n);
/* The share keys for a landed window by its frames (the base job's
 * boxes; share = px): ftw_tasks' keys for a window the plan no longer
 * holds. -> out: the text. */
int ftw_share_keys(ftw* w, const int* frames, int n, double px);
/* A focus sweep scored (the page's half of a sweep task): reset, then
 * each crop: ftw_sweep_add with its files (<name>_f<k>.raw, .cal, .faul
 * or NULL/0, .txt: px, x, bin read there) as ft's focus bracket read
 * them (flat field, faulty pixels at x, the colour rows realigned,
 * ft_measure_green_sharpness), or ftw_sweep_point with a score;
 * out: {"sharp"}. ftw_sweep_decide: the first sweep had n crops, at ppi
 * and bin: cli_focus_bracket's rule with one follow-up: out
 * {"offset":N} (ft_find_peak's top, rounded) | {"sweep":[..]} (the peak
 * at an end of the first sweep: the offsets not yet scanned of a sweep
 * of n centred there) | {"none":"<why>"} (a flat response, under 3 %, no
 * peak, or the peak still at an end after the follow-up; with "edge":1
 * when the peak stayed at an end: calibration rule (a)); each with
 * "stats" (the scores, for the ledger) and "step". Returns 0 or -1. */
int ftw_sweep_reset(ftw* w);
int ftw_sweep_add(ftw* w, double offset, const unsigned short* raw,
                  size_t raw_n, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n);
int ftw_sweep_point(ftw* w, double offset, double sharpness);
int ftw_sweep_decide(ftw* w, int n, double ppi, int bin);
/* The pre-scan check judged (spec 5): the crops scored as for a sweep
 * (ftw_sweep_reset, _add or _point), cell the map's offset they were
 * centred on, at ppi and bin. out: {"in_spec":1,"peak","stats"} or
 * {"in_spec":0,"why","peak" (when there is one),"stats"}: out of spec
 * at an end crop, more than DOF95/2 (at ppi x bin) from cell, a flat
 * response or no peak. Never asks for more crops. Returns 0 or -1. */
int ftw_check_decide(ftw* w, double cell, double ppi, int bin);

/* ------------------------------------------------------------ focus map */

/* The focus map (spec 2026-11-14, libft's ft_focusmap): Sancho's
 * focusmap.txt as the page read it (GET /api/focusmap; NULL/0: empty).
 * Returns the cells, or -1 (a corrupt text: the map emptied, error
 * said). The page keeps it in step: every line it PUTs comes from
 * ftw_focusmap_sweep or ftw_focusmap_pass, which change it here first. */
int ftw_focusmap_load(ftw* w, const char* text, size_t n);
/* the holder ids in the map, in order -> out: ["id",...]; their count */
int ftw_focusmap_holders(ftw* w);
/* What planning uses: the holder loaded (ft_is_focusmap_holder), the
 * "fill gaps" setting (0/1, off by default) and whether this strip's
 * pre-scan check was done (0/1). ftw_tasks refuses until this is set. */
int ftw_focusmap_use(ftw* w, const char* holder, int fill, int checked);
/* A sweep's peak at (the holder, bucket, block): offset, conf 1, date
 * (YYYYMMDD) -> out: the cell's line, to PUT. */
int ftw_focusmap_sweep(ftw* w, int bucket, int block, double offset, int date);
/* A passed check there: conf + 1, date -> out: the cell's line. -1 when
 * there is no measured cell. */
int ftw_focusmap_pass(ftw* w, int bucket, int block, int date);
/* The calibration rule (b) at ppi x bin's bucket: -> out
 * {"bucket","cells","median","dof95","warn"} (warn 1: "focus
 * calibration required at <bucket>"; dof95 at the bucket, bin 1). */
int ftw_focus_calibration(ftw* w, double ppi, int bin);

/* The in-scan watch (spec 7, advisory, untuned). ftw_band_ratio: a
 * landed frame's green band ratio (ft_measure_band_ratio) -> out
 * {"ratio"} (null: none). ftw_region_sharpness: lines y0..y0+ny, pixels
 * x0..x0+nx of a window scan's raw (its .cal, .faul or NULL/0, .txt: px,
 * x, bin), scored as ftw_sweep_add scores a crop -> out {"sharp"}. */
int ftw_band_ratio(ftw* w, int frame);
int ftw_region_sharpness(ftw* w, const unsigned short* raw, size_t raw_n,
                         const unsigned short* cal, size_t cal_n,
                         const char* faul, size_t faul_n, const char* meta,
                         size_t meta_n, int x0, int nx, int y0, int ny);

/* the page's heap */
void* ftw_alloc(size_t n);
void ftw_release(void* p);

#endif
