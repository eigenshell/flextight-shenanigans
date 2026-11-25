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
/* the papers -> out: [{"id","name","modes":["negative"|"slide"|"bw"...]}]
 * (an emulsion with "papers":true prints on those of its mode) */
int ftw_papers(ftw* w);

/* the landing page's resolutions, one per ppi[i] -> out: [{"ppi","mp",
 * "px","dmax"[,"dmax_scale","dmax_taken"]}]: mp = a 36x24 frame's
 * megapixels (one decimal), px = its long side (the planner's target,
 * FT_SHARE_FULL_FRAME_LONG_MM), dmax = the per-read Dmax (R) from this
 * scanner's measurements (ft_estimate_dmax on today's optics limits
 * FT_SCALE_MIN_PPI, FT_SCALE_MAX_PPI, the lens of ftw_lens and the table of
 * ftw_dmax_load / ftw_dmax_measure) to one decimal, with the scale and
 * date of the measurement it came from; null where there is none (no
 * measurement yet: the page shows #N/A). -1 for a ppi no bin reaches. */
int ftw_resolutions(ftw* w, const double* ppi, int n);
/* the holders -> out: [{"name","label","frames"}] */
int ftw_holders(ftw* w);

/* the planner's focus fit: the box's focus.txt (default: libft's
 * built-in curve, ft_lens_default) */
int ftw_lens(ftw* w, const char* text, size_t n);
/* this scanner's measured Dmax: its dmax.txt (ft_dmax_text.h) replaces
 * the engine's table; empty text: no measurements */
int ftw_dmax_load(ftw* w, const char* text, size_t n);
/* measure Dmax from a scan's calibration lines (ft_measure_dmax): cal
 * its .cal (cal_n bytes), meta its .txt (px, ppi, bin), taken one word
 * (the page's date). The measurement replaces the table's row at its
 * scale -> out: the table's new dmax.txt, for the box. -1 when the burst
 * cannot be measured (too few lines, clipped, not clean). */
int ftw_dmax_measure(ftw* w, const unsigned char* cal, size_t cal_n,
                     const char* meta, size_t meta_n, const char* taken,
                     size_t taken_n);
/* the 95 % depth of field in tandem focus steps at an optical scale
 * (ppi x bin) and bin, on that lens (ft_estimate_depth_of_field95) */
double ftw_dof95(const ftw* w, double scale, int bin);

/* strip.job. ftw_job_load: the preview's job (strip.preview.job, every
 * frame as detected), the base every plan starts from (the planner
 * excludes frames). ftw_plan_load: the job as planned on the box
 * (strip.job: sizes, windows, done). ftw_plan: re-plan the base with a
 * size per frame (px[i] for its i-th frame: 0 skip, FT_SHARE_4MP_PIXELS,
 * FT_SHARE_6MP_PIXELS, ...) and a peek per frame (peek[i] 0/1: a focus
 * peek before its window; NULL: none; frames with another px or peek
 * never share a window); the number of windows. ftw_job_text: the planned
 * job's text (else the base's) -> out. ftw_job_json -> out: {"film":
 * "neg|slide","holder","windows","frames":[{"n","type","low","x","y",
 * "w","h","px","ppi","group","done","dof"}]}: the base's frames, their
 * boxes in the preview image's pixels (strip.png; x = the "x=" line of
 * the preview's strip.raw.txt, NULL/0: the standard preview's),
 * px/ppi/group/done from the plan (0/0/0/false without one), dof:
 * ftw_dof95 at the planned frame's ppi and bin (0 unplanned). */
int ftw_job_load(ftw* w, const char* text, size_t n);
int ftw_plan_load(ftw* w, const char* text, size_t n);
int ftw_plan(ftw* w, const double* px, const int* peek, int n);
int ftw_job_text(ftw* w);
int ftw_job_json(ftw* w, const char* preview_txt, size_t n);
/* a crop: frame's box in the preview image's pixels (as ftw_job_json
 * gives it: x along, y across, w, h; preview_txt as there) becomes the
 * base job's window, checked as the box checks jobs (inside the holder);
 * the crop also marks the frame is_done = false (its old scan is stale).
 * -> out: the base job's text (strip.preview.job). The plan is not
 * rerun: call ftw_plan. */
int ftw_frame_box(ftw* w, int frame, const double* box, const char* preview_txt,
                  size_t n);
/* the job's frames and next_frame from a snapshot's text (undo, redo, the
 * page's strip.job on load): the [strip] section stays, the plan's fields
 * are cleared, the changed frames are cut again, the retired numbers' cuts
 * dropped (their strip.print entries stay: an undo or redo brings the
 * number back) -> out: {"n":[changed],"text":the job's text} */
int ftw_frames_set(ftw* w, const char* text, size_t n);
/* a drawn frame: box in the preview's pixels (as ftw_frame_box), a USER
 * frame numbered next_frame; refused when it is under 3 x 3 mm, overlaps
 * another frame, is outside the holder or the job holds 64 -> out:
 * {"n":[the number],"text":...} */
int ftw_frame_add(ftw* w, const double* box, const char* preview_txt, size_t n);
/* frame split at the preview's along position at: two USER frames touching
 * there, the upper one keeping the number, the other next_frame; refused
 * for a part under 3 mm along -> out: {"n":[left,right],"text":...} */
int ftw_frame_split(ftw* w, int frame, double at, const char* preview_txt,
                    size_t n);
/* frame merged with the next in strip order: one USER frame, their union
 * (the gap included, no prompt), the lower number kept, the other retired;
 * refused for the last frame or a union over a third frame -> out:
 * {"n":[the kept number],"text":...} */
int ftw_frame_merge(ftw* w, int frame, const char* preview_txt, size_t n);
/* a re-detect: the old job's user frames into the new detection (w->job),
 * their numbers kept and moved by the median shift of the frames that
 * matched; a detected frame over a user frame is dropped; the rest number
 * from next_frame -> out: {"n":[the user frames],"shift":[along, across] or
 * null,"text":...} */
int ftw_frames_redetect(ftw* w, const char* old_text, size_t n,
                        const char* preview_txt, size_t m);

/* strip.print: load (or start one: ftw_print_new), change the emulsion
 * (frames whose clicks it does not take go back to auto; their count),
 * read and set one frame's clicks (cmyd[4]) and turn (degrees clockwise:
 * 0 90 180 270; ftw_print_rotation returns it), and write (-> out, the
 * file text). ftw_print_emulsion -> out: the emulsion's id. The turn
 * applies to ftw_display, ftw_jpeg and ftw_zip. */
int ftw_print_load(ftw* w, const char* text, size_t n);
int ftw_print_new(ftw* w, const char* emulsion);
int ftw_print_emulsion(ftw* w, const char* emulsion);
/* strip.print's paper ("" = the emulsion's own print) -> out: its id;
 * one that does not print the emulsion is refused */
int ftw_print_paper(ftw* w, const char* paper);
/* -> out: {"emulsion","paper"} ("" = none) */
int ftw_print_film(ftw* w);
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
/* every [frame N] of strip.print -> out: [{"n", "cmyd": [c, m, y, d],
 * "rot", "name"}], by frame number. Returns their count. */
int ftw_print_state(ftw* w);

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
/* The quick scan's JPEG, written while the window scans (spec
 * 2026-11-14 decision 17): one handle per frame, several open at once.
 * ftw_jpeg_begin: the window's .cal (bytes), .faul and defects (NULL/0:
 * none) and .txt (ppi, px, x, y, bin, the share_frame boxes), and frame,
 * one of its share_frames. The box is the preview's (holder mm, mapped as
 * ftw_cut maps it; no detection, no bleed). The print is the live strip
 * preview's (ftw_strip_print: strip.print's emulsion, the strip's
 * balance, measured now from the streamed preview's rows; refused
 * without them) with the frame's clicks; no NR, no sharpening, no resize.
 * The rows go in scan order (a row = a line across the film), the turn
 * in the EXIF Orientation (5, or 2 / 7 / 4 for strip.print's 90 / 180 /
 * 270). Returns the handle (1..), out: the JPEG's first bytes (SOI to
 * SOS). ftw_jpeg_lines: the window's next raw lines (px x 3 samples of
 * 2, n bytes), every line from the window's first, the same lines to
 * every open handle; out: the bytes they encoded; returns the frame's
 * rows still to come (0: call ftw_jpeg_end; lines after it are ignored).
 * ftw_jpeg_end: out: the JPEG's last bytes (EOI), ftw_text: its .jpg.txt
 * (ft_format_share_print_text with no NR or sharpening, rotate= when
 * turned); refused (-1) before the last row. ftw_jpeg_abort: the handle
 * let go, no bytes. Both end the handle either way. The bytes are
 * ft_encode_jpeg_with's for the same rows (standard Huffman tables:
 * there is no first pass), whatever the chunking. Memory per handle: the
 * window's flat field (px x 3 floats, twice), 2k + 1 lines of the frame
 * (k = 12 / bin), one JPEG block row and the print tables while its rows
 * come. */
int ftw_jpeg_begin(ftw* w, int frame, const unsigned short* cal, size_t cal_n,
                   const char* faul, size_t faul_n, const char* meta,
                   size_t meta_n, const char* defects, size_t defects_n);
int ftw_jpeg_lines(ftw* w, int handle, const unsigned short* raw, size_t n);
int ftw_jpeg_end(ftw* w, int handle);
int ftw_jpeg_abort(ftw* w, int handle);
/* A frame's DNG, written while its window scans (one-scan-path spec rule
 * 2): the raw negative, linear 16-bit RGB, flat-fielded with the
 * window's own calibration lines, the Faul Pixs pixels repaired, the
 * CCD's colour rows realigned, no inversion (libft's ft_flatfield and
 * ft_dng_stream: byte for byte Sancho's archive DNG), one handle per
 * frame, several open at once, beside the JPEG handles.
 * ftw_dng_begin: the window's .cal (bytes), .faul (NULL/0: none) and
 * .txt, frame one of its share_frames (its box mapped as the live JPEG
 * maps it, ft_locate_share_frame), or 0 for the whole window (px, x,
 * bin, ppi, lines from the .txt; every realigned row, every pixel: the
 * archive DNG), the ImageDescription (at most 511 bytes) and DateTime
 * ("YYYY:MM:DD HH:MM:SS", or 0 bytes for none). The Orientation shows
 * the frame as its print turns it (5 unturned; frame 0 always 5). Returns
 * the handle (1..), out: the file's first bytes (the header), ftw_text:
 * "box=<first row> <first column> <rows> <columns>\nppi=<ppi>\n".
 * ftw_dng_lines: the window's next raw lines (px x 3 samples of 2, n
 * bytes), every line from the window's first; out: the rows they
 * completed (the file's next bytes); returns the frame's rows still to
 * come (0: call ftw_dng_end; lines after it are ignored).
 * ftw_dng_end: refused (-1, "dng: R of N rows") before the last row;
 * nothing to add (the file is whole once its last row is out).
 * ftw_dng_abort: the handle let go. Both end the handle either way.
 * Memory per handle: the window's flat-field core (px x 30 bytes) and
 * ring (px x 18 x 12 / bin x 2 bytes, 720 KB at 10000 px, bin 1). */
int ftw_dng_begin(ftw* w, int frame, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n, const char* description, size_t description_n,
                  const char* date_time, size_t date_time_n);
int ftw_dng_lines(ftw* w, int handle, const unsigned short* raw, size_t n);
int ftw_dng_end(ftw* w, int handle);
int ftw_dng_abort(ftw* w, int handle);
/* every landed frame's JPEG and text, <base>_frameNN.jpg(.txt), in a
 * store-only zip -> out */
int ftw_zip(ftw* w, const char* base);

/* ------------------------------------------------------------ queue */

/* The plan's windows (ftw_plan or ftw_plan_load: every group with an
 * included frame not yet done) as the scanner queue's tasks, in the JSON
 * ftwebd's POST /api/tasks takes: window in integer micrometres (the mm
 * rounded here, once), ppi an integer, the group's bin, its frames, a
 * name stable for the same window ("w<frames>_h<hash>": the frames, then
 * FNV-1a 32 of the window's numbers), then "wait"; kind "share". The
 * focus (spec 2026-11-25): the prior (rule 2) is the holder + bucket's
 * base (ft_get_focusmap_base: its peaks' median, else between its
 * nearest measured buckets, else the nearest, else 0) plus this strip's
 * deviation (ftw_focus_strip_*: its nearest measured frame's, against
 * its bucket's base now); a window whose frames peek (ftw_plan), with
 * room for a crop band (1 mm, FT_FOCUS_W_MIN_MM across, ft_find_focus_
 * band: textured, then the most light), searches from it
 * (rules 3, 4: its first 1 or 2 crops), unless the holder's history drops
 * the crops (rule 9, "skipped":1); else it scans at the prior.
 * -> out: [{"task":{...},"keys":"<share keys>","scale","step","n","source"
 * (offset|search),"bucket","scan" (the prior),"base","base_source"
 * (ft_focusmap_base_source),"deviation","skipped","dof", with a band
 * "frame","band" (mm along), a search's "width","reference","typical",
 * "lean"}];
 * the window count. keys: what ft scan --job appended to a window's .txt
 * (ft_write_share_metadata): ftw_cut needs them. */
int ftw_tasks(ftw* w, const char* strip);
/* The share keys for a landed window by its frames (the base job's
 * boxes; share = px): ftw_tasks' keys for a window the plan no longer
 * holds. -> out: the text. */
int ftw_share_keys(ftw* w, const int* frames, int n, double px);
/* A focus sweep scored (the page's half of a sweep task): reset, then
 * each crop: ftw_sweep_add with its files (<name>_f<k>.raw, .cal, .faul
 * or NULL/0, .txt: px, x, bin read there) as ft's focus bracket read
 * them (flat field, faulty pixels at x, the colour rows realigned)
 * and scored by their grain (ft_measure_grain_sharpness, the sensor
 * noise of the crop's own calibration taken out), or ftw_sweep_point
 * with a score; out: {"sharp"}. ftw_search_decide decides. Returns 0 or
 * -1. */
int ftw_sweep_reset(ftw* w);
int ftw_sweep_add(ftw* w, double offset, const unsigned short* raw,
                  size_t raw_n, const unsigned short* cal, size_t cal_n,
                  const char* faul, size_t faul_n, const char* meta,
                  size_t meta_n);
int ftw_sweep_point(ftw* w, double offset, double sharpness);

/* The focus search (spec 2026-11-25, libft's ft_focus_search) over the
 * crops scored so far (ftw_sweep_reset, then _add or _point for each;
 * a crop scored by its grain, ft_measure_grain_sharpness): at ppi and
 * bin, from centre (the task's "scan"), the bucket's width ratio (0: not
 * measured), the band's reference score (0: none), the bucket's typical
 * in-focus score (the task's "typical"; 0: unknown, no two-crop stop),
 * lean (+1/-1).
 * -> out {"next":N} (scan it, decide again) | {"peak","top","width" (the
 * measured k / the model's, 0 none),"crops"} | {"none":"<why>","edge"
 * (1: no peak inside the reach, calibration rule a)}; each with "step"
 * and "stats" (the scores, for the ledger). Returns 0 or -1. */
int ftw_search_decide(ftw* w, double ppi, int bin, double centre, double width,
                      double reference, double typical, int lean);
/* Rule 7, after the window scanned at window_offset: its own lines over
 * the crop band scored window_score (ftw_region_sharpness), with the
 * search's crops (replayed as for ftw_search_decide). -> out {"peak",
 * "top","width","off" (|peak - window_offset|),"dof","soft" (1: off by
 * more than DOF95/2)} | {"none":1}. Returns 0 or -1. */
int ftw_search_after(ftw* w, double ppi, int bin, double window_offset,
                     double window_score);
/* The strip's measured frames (strip.focus): load its text (NULL/0:
 * none; other keys skipped) -> the frames read; put one frame's result
 * (its band's middle along, bucket, the focus, the base it planned from,
 * the band's in-focus score) -> out: the whole strip.focus text to PUT.
 * Returns the count, 0 or -1. */
int ftw_focus_strip_load(ftw* w, const char* text, size_t n);
int ftw_focus_strip_put(ftw* w, int frame, double band_mm, int bucket,
                        double offset, double base, double top);

/* ------------------------------------------------------------ focus map */

/* The focus map (specs 2026-11-14 and 2026-11-16, libft's
 * ft_focusmap): Sancho's focusmap.txt as the page read it (GET
 * /api/focusmap; NULL/0: empty). Returns its records (cells and holder
 * + bucket records), or -1 (a corrupt text: the map emptied, error
 * said). The page keeps it in step: every
 * line it PUTs comes from ftw_focusmap_sweep, ftw_focusmap_offset,
 * ftw_focusmap_peak or ftw_edge_join, which change it here first. */
int ftw_focusmap_load(ftw* w, const char* text, size_t n);
/* the map's keys that are no holder type (old holder ids: read, kept,
 * never planned from or written), in order -> out: ["id",...]; their
 * count */
int ftw_focusmap_unknown(ftw* w);
/* What planning uses: the strip's holder type (ft_find_holder).
 * ftw_tasks refuses until this is set. */
int ftw_focusmap_use(ftw* w, const char* holder);
/* A sweep's peak at (the holder, bucket, block): the map's version-1
 * cell's offset, conf 1, date (YYYYMMDD) -> out: the cell's line. */
int ftw_focusmap_sweep(ftw* w, int bucket, int block, double offset, int date);
/* A focus search's result into the holder + bucket's history (rule 6,
 * ft_record_focusmap_peak): offset, crops, miss (|offset - the prior|),
 * width (measured k / the model's, 0 none), top (the band's in-focus
 * score, 0 none), date -> out: the peaks line, to PUT. */
int ftw_focusmap_peak(ftw* w, int bucket, double offset, int crops, double miss,
                      double width, double top, int date);
/* A share sweep's peak as the holder + bucket's offset: conf 1, date
 * -> out: its offset line, to PUT. */
int ftw_focusmap_offset(ftw* w, int bucket, double offset, int date);

/* The live edge check (spec 2026-11-16 rule 3, libft's ft_edgeband): one
 * window scan's lines as they come. ftw_edge_begin: the holder's
 * (ftw_focusmap_use) bucket, the window's .cal lines (bytes) and .txt
 * (px, ppi),
 * its first line along the strip (mm) and the preview's .txt (NULL/0:
 * no marks). ftw_edge_lines: raw lines (px x RGB 16-bit; n bytes),
 * ftw_edge_end: the
 * scan ended; both -> out: {"blocks":[{"block","mm":[a,z],"at":[a,z]
 * (preview lines along, with a preview),"edges","spread" (um or null),
 * "verdict" (none|learning|in|out)}],"low","high" (the band, null while
 * it learns),"strips"} with the blocks measured since the last call.
 * ftw_edge_join: the ended scan's in-band (or learning) blocks into the
 * history (is_new_strip: the strip's first scan to join) -> out: the
 * edge line to PUT ("" when none joined); the blocks joined; the scan
 * let go. Returns 0, the count, or -1 (said). */
int ftw_edge_begin(ftw* w, int bucket, const unsigned short* cal, size_t cal_n,
                   const char* meta, size_t meta_n, double along_mm,
                   const char* preview_txt, size_t preview_n);
int ftw_edge_lines(ftw* w, const unsigned short* raw, size_t n);
int ftw_edge_end(ftw* w);
int ftw_edge_join(ftw* w, int is_new_strip);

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

/* the stream encodings (a HEADER's encoding=, libft's ft_companding.h).
 * ftw_decode_table: the encoding's decode table -> out: 256 samples, 2
 * bytes each little-endian, indexed by code (the page widens an 8-bit
 * preview line with it). 0, or -1: an encoding libft does not know.
 * ftw_dark_offsets: the scan's CAL lines (n bytes, whole lines of
 * samples_per_line 16-bit samples, in order; partial last line ignored)
 * -> out: the dark offsets (R, G, B), 3 x 2 bytes little-endian, as
 * Sancho encodes with them (ft_companding_dark_*: the first 100 lines'
 * lowest sample per channel minus 8; none: 0). Widen an 8-bit sample s
 * of channel c as offset[c] + table[s]. 0, or -1: samples_per_line not
 * a positive multiple of 3. */
int ftw_decode_table(ftw* w, const char* encoding);
int ftw_dark_offsets(ftw* w, const unsigned char* cal, size_t n,
                     int samples_per_line);

#endif
