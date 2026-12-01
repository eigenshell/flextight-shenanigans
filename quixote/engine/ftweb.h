/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ftweb: the web page's engine (ftweb.wasm). Everything the page does
 * with pixels and files is here, in C on libft's browser tier; the page's
 * JS only moves bytes between the box (GET/PUT), this engine and the DOM.
 *
 * One strip at a time (one ftw): its streamed preview, strip.job and
 * strip.print, and each frame's JPEG and DNG written while its window
 * scans.
 *
 * Calls return 0 (or a count) or -1 with ftw_error() set. Results that
 * are bytes (JSON, file texts, JPEG, DNG) go to the out buffer:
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
/* the last text: ftw_jpeg_end's .jpg.txt, ftw_dng_begin's box,
 * ftw_strip_proxy's size */
const char* ftw_text(const ftw* w);

/* libft's version (FT_VERSION, e.g. "1.0.0-alpha1") -> out: the text;
 * what scan.json's versions.libft records */
int ftw_version(ftw* w);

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
/* The holder after a preview (ft_decide_holder): choice the landing
 * page's pick (a holder type or "auto"), code the preview END record's
 * holder_code ("770C", "none", "unclear"; "": not read) -> out:
 * {"type","code","note"}: type the holder type (the pick, or the one
 * the barcode named for "auto"; null: none), code as given (null: not
 * read), note what the page should say ("" nothing). -1 for a code
 * that is none of those. */
int ftw_holder_decide(ftw* w, const char* choice, const char* code);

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
 * px/ppi/group/done from the plan (0/0/0/false without one), dof: the
 * 95 % depth of field in focus steps on the lens of ftw_lens
 * (ft_estimate_depth_of_field95) at the planned frame's ppi and bin (0
 * unplanned). */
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
 * applies to ftw_preview_print, ftw_jpeg_begin and ftw_dng_begin. */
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
/* a frame's name, its files' name without extension ("" clears;
 * file-safe characters only). */
int ftw_print_set_name(ftw* w, int frame, const char* name);
int ftw_print_text(ftw* w);
/* every [frame N] of strip.print -> out: [{"n", "cmyd": [c, m, y, d],
 * "rot", "name"}], by frame number. Returns their count. */
int ftw_print_state(ftw* w);

/* a frame of the streamed preview (ftw_stream_*) printed with
 * strip.print's emulsion, clicks and turn, its own balance (per-frame:
 * its preview crop's stats proxy, as its JPEG takes it) and the job's
 * film base, at most long_edge px
 * -> out: RGBA rows; *pw x *ph. The review's view of a frame before it
 * is scanned. */
int ftw_preview_print(ftw* w, int frame, int long_edge, int* pw, int* ph);
/* the standard preview's px per line (strip.raw's lines while it scans) */
int ftw_preview_px(void);
/* dust removal on a preview frame (the page's dust.js runs the network).
 * ftw_preview_frame: frame's pixels as the network reads a DNG's rows:
 * 16-bit RGB little-endian (ft_quantise_dng_sample), x along as the frame
 * is cut -> out: the rows; text "columns=C\nrows=R\n". ftw_preview_dust:
 * the same rows cleaned: the frame prints from them (ftw_preview_print;
 * its balance stays the frame's own) until it is cut again; a sample the
 * cleaning left as it was keeps the frame's own value; rows NULL (n 0):
 * the frame prints as scanned again. ftw_preview_dusted: 1 printing
 * cleaned, 0 not, -1 no such frame. */
int ftw_preview_frame(ftw* w, int frame);
int ftw_preview_dust(ftw* w, int frame, const unsigned char* rows, size_t n);
int ftw_preview_dusted(ftw* w, int frame);
/* the live bar while the preview scans. ftw_live_begin: strip.raw.cal
 * (written before the raw, bytes) and the px per line: its dark and white
 * lines, told apart by their level (ft_split_calibration). ftw_live_rows: whole
 * raw lines (px x 3 samples each, as strip.raw holds them) -> out: RGBA rows,
 * one per line; the line count. The film as scanned (a negative stays a
 * negative): per column (raw - dark) / (white - dark), clamped, gamma 1/2.2;
 * the same whatever the chunking. ftw_strip_print: once the stream has its rows
 * (ftw_stream_*), the whole strip printed with strip.print's emulsion and
 * the strip's own balance: measured over every row the stream has so far
 * (the frames and the gaps between, never one frame's crop; measured
 * again as more come), the job's film base else estimated from it, no
 * clicks, no turn; at most long_edge px along -> out: RGBA rows, across
 * the strip (*pw x *ph); returns the stream's rows they stand for. Once
 * the strip has its proxy (below), the balance is the proxy's. */
int ftw_live_begin(ftw* w, const unsigned short* cal, size_t cal_n, int px);
int ftw_live_rows(ftw* w, const unsigned short* raw, size_t n, int px);
int ftw_strip_print(ftw* w, int long_edge, int* pw, int* ph);
/* The strip's proxy (library spec, plan Q5): the one source of the
 * strip's balance (the live strip's print, ftw_strip_print; a frame's
 * print is balanced on the frame alone). Its pixels: the
 * stats proxy of every row the streamed preview has (ft_make_share_proxy:
 * the long side, along the strip, FT_PRINT_STATS_EDGE_PIXELS = 512 px,
 * the other side to scale: about 71 px for a 24 mm strip), each sample
 * quantised to 16 bits as a DNG stores it (ft_quantise_dng_sample) and
 * read back as samples / 65535 (as ft_parse_dng reads them): the scan's
 * balance and a re-apply's from raw/strip.dng are the same numbers.
 * It is made at ftw_stream_end from all the preview's rows, or, for a
 * preview stopped before its end, at its first use (ftw_strip_proxy)
 * from the rows it had; ftw_proxy_load replaces it;
 * ftw_stream_begin drops it (ftw_job_load keeps it). Until there is one,
 * ftw_strip_print measures a proxy of the rows in hand, made the same
 * way and not kept.
 * ftw_strip_proxy: the proxy as a linear 16-bit DNG (ft_dng_stream, as
 * a frame's DNG: rows are lines across the film, Orientation 5, XResolution
 * the preview's 525 ppi scaled as the proxy), with the ImageDescription
 * (at most 511 bytes) and DateTime ("YYYY:MM:DD HH:MM:SS", or 0 bytes for
 * none) -> out: the file's bytes, ftw_text: "proxy=<width> <height>\nppi=
 * <ppi>\n" (width across, height along). -1 without a proxy and without
 * preview rows to make one.
 * ftw_proxy_load: a proxy's DNG bytes (raw/strip.dng, as ftw_strip_proxy
 * wrote it) as the strip's proxy: recover() and re-apply, with the job
 * (ftw_job_load: the film and its base) and strip.print. Refused: not a
 * DNG ft_parse_dng reads, or a long side over 512 px (not a proxy). */
int ftw_strip_proxy(ftw* w, const char* description, size_t description_n,
                    const char* date_time, size_t date_time_n);
int ftw_proxy_load(ftw* w, const unsigned char* dng, size_t n);
/* the streamed preview: frames found as the preview arrives.
 * ftw_stream_begin: strip.raw.cal (written before the raw), .faul
 * (NULL/0: none), strip.raw.txt (a standard preview) and the film (slide
 * 1, else negative), sizes in bytes; starts an empty base job (the
 * stream's frames, holder 24x217) and drops any earlier preview.
 * ftw_stream_feed: the next whole raw lines (n bytes), as the live bar reads
 * them: calibrated (develop's stages, line by line), kept and fed to the
 * streaming detector (ft_stream_detect.h); every frame it seals joins
 * the base job and the preview (ftw_preview_print, its own balance).
 * ftw_stream_end: the strip ended: the open run sealed too, the strip's
 * proxy made from every row (ftw_strip_proxy above). Both return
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
 * one of its share_frames, and thumb_long_edge: the thumb's long side
 * in px (0: no thumb). The box is the preview's (holder mm,
 * ft_locate_share_frame; no detection, no bleed). The print is the
 * frame's preview's (ftw_preview_print: strip.print's emulsion, the
 * frame's own balance from its preview crop; refused when the frame is
 * not in the preview) with the frame's clicks; no sharpening, no
 * resize. The thumb: the JPEG's printed
 * rows, still linear (before the output encoding), box-averaged as they
 * come (thumb column = column x tw / width, row = row x th / height,
 * integer division; tw x th = the frame scaled to thumb_long_edge as
 * ft_get_resized_size rounds it, never up), then encoded as the JPEG is
 * (sRGB soft, dithered to 8 bits, quality FT_JPEG_QUALITY, the sRGB ICC
 * profile, the JPEG's ppi scaled with it, the same EXIF Orientation; no
 * comment).
 * The rows go in scan order (a row = a line across the film), the turn
 * in the EXIF Orientation (5, or 2 / 7 / 4 for strip.print's 90 / 180 /
 * 270). Returns the handle (1..), out: the JPEG's first bytes (SOI to
 * SOS). ftw_jpeg_lines: the window's next raw lines (px x 3 samples of
 * 2, n bytes), every line from the window's first, the same lines to
 * every open handle; out: the bytes they encoded; returns the frame's
 * rows still to come (0: call ftw_jpeg_end; lines after it are ignored).
 * ftw_jpeg_end: out: the JPEG's last bytes (to EOI), then the thumb's
 * whole file (nothing without a thumb); returns the count of the JPEG's
 * bytes (out from there on is the thumb). ftw_text: its .jpg.txt
 * (ft_format_share_print_text with no NR or sharpening, rotate= when
 * turned); refused (-1) before the last row. ftw_jpeg_abort: the handle
 * let go, no bytes. Both end the handle either way. The bytes are the
 * same whatever the chunking (ft_jpeg.h's stream). Memory per handle: the
 * window's flat field (px x 3 floats, twice), 2k + 1 lines of the frame
 * (k = 12 / bin), one JPEG block row and the print tables while its rows
 * come; with a thumb, one thumb row's sums (tw x 3 doubles), its JPEG
 * block row and its bytes so far. */
int ftw_jpeg_begin(ftw* w, int frame, const unsigned short* cal, size_t cal_n,
                   const char* faul, size_t faul_n, const char* meta,
                   size_t meta_n, const char* defects, size_t defects_n,
                   int thumb_long_edge);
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
 * nothing to add (the file is whole once its last row is out) -> out:
 * {"sha256":"<64 hex>","bytes":N}, the SHA-256 (ft_sha256, worked out as
 * the bytes went out) and the count of every byte the handle gave: the
 * header and every row, the whole file (scan.json's frames[].raw).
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

/* Re-apply (library spec "Viewer", plan C1): a frame's JPEG and thumb
 * made again from its DNG (raw/NN.dng, as ftw_dng_* wrote it) with the
 * recipe set on this ftw first: the print (ftw_print_new with the scan's
 * stock, ftw_print_paper its look, ftw_print_clicks and ftw_print_rotate
 * the frame's clicks and turn) and the job (ftw_job_load: the film and
 * its base). The balance is the frame's own, measured from the DNG's
 * rows first (ftw_render_measure: averaged into stats-proxy boxes, as
 * the editor's ftw_look_rows does), so the DNG is read twice. The row
 * print is the quick JPEG's (ftw_jpeg_*: the same text, settings, thumb
 * and bytes per printed row), the rows the DNG's 16-bit samples / 65535
 * in place of the window's flat-fielded lines. The scan-time JPEG's
 * balance came from the frame's preview crop: a render of an unchanged
 * recipe is near it, not equal (another scan of the box). One render at a time
 * on an ftw; memory: one row (columns x 3 floats), one JPEG block row and the
 * thumb's (as ftw_jpeg_begin's), never the frame. ftw_render_begin: frame (its
 * clicks and turn in the print), head the DNG's first head_n bytes (at least
 * its header: ft_parse_dng_header, the page reads the first 256 KiB), file_n
 * the file's whole size, thumb_long_edge as ftw_jpeg_begin's (0: no thumb). The
 * DNG must be a linear 16-bit RGB DNG whose strips are one run
 * (ft_dng_stream's: the rows one after the other). An open render is let go
 * first. 0 -> out: nothing yet, ftw_text: "rows=<n>\ncolumns=<n>
 * \ndata=<the first row's file offset>\nrow_bytes=<n>\n" (row r is the
 * file's bytes data + r x row_bytes, row_bytes = columns x 6). -1 said.
 * ftw_render_measure: the DNG's next whole rows (n bytes, from data on,
 * a band at a time, every row once) into the frame's balance; returns
 * the rows still to come; at the last (0): the balance measured and the
 * JPEG begun, out: its first bytes (SOI to SOS). -1 said.
 * ftw_render_rows (refused until measured): the DNG's whole rows again
 * from the first, as the file holds them
 * (n bytes, from data on; a band at a time); out: the bytes they
 * encoded; returns the rows still to come (rows after the last are
 * ignored).
 * ftw_render_end: as ftw_jpeg_end (out: the JPEG's last bytes, then the
 * thumb's whole file; returns the count of the JPEG's bytes; ftw_text:
 * the print's text; -1 before the last row); ftw_render_abort: the
 * render let go (0, also with none open). Both end the render. */
int ftw_render_begin(ftw* w, int frame, const unsigned char* head,
                     size_t head_n, size_t file_n, int thumb_long_edge);
int ftw_render_measure(ftw* w, const unsigned char* rows, size_t n);
int ftw_render_rows(ftw* w, const unsigned char* rows, size_t n);
int ftw_render_end(ftw* w);
int ftw_render_abort(ftw* w);
/* A frame's noise reduction for the JPEGs begun after (ftw_jpeg_begin,
 * ftw_render_begin; scan.json frames[].detail): nr_sensor times the
 * noise profile's sigma, nr_chroma times nr_sensor, each 0 to 16;
 * nr_sensor 0: none. A frame never set takes ft_share_detail (1 and 2).
 * 0, -1 said. */
int ftw_detail(ftw* w, int frame, double nr_sensor, double nr_chroma);
/* A frame's DNG held smaller for the library's editor, printed as a
 * render prints it (the recipe set on this ftw first, as for
 * ftw_render_begin: the print and the job; the frame's own balance from
 * copy 0's rows in stats-proxy boxes, as ftw_render_measure; measured
 * again for another emulsion or paper), without its noise reduction. The DNG's
 * rows are averaged into boxes of the look's size; copy 0 as scanned, copy 1
 * the same rows with the dust off (the page's dust.js, at the DNG's own
 * resolution). Memory: the look's pixels per copy, one look row of sums, never
 * the frame. One look per ftw. ftw_look_begin: frame, head, head_n and file_n
 * as ftw_render_begin's, long_edge the look's long side at most (never larger
 * than the DNG). An open look is let go first. 0 -> ftw_text: "rows=, columns=,
 * data=, row_bytes=" as ftw_render_begin's, then "width=<n>\nheight=<n>\n" (the
 * look's size). -1 said.
 * ftw_look_rows: the DNG's next whole rows (n bytes, from data on) into
 * copy 0, or cleaned 1 copy 1; returns the rows still to come for it.
 * No rows (NULL, 0): that copy begun again (all its rows to come).
 * ftw_look_print: copy 0 or 1 (all its rows in, and copy 0's: the
 * balance) printed with the print's
 * emulsion, paper and the frame's clicks, at most long_edge on its long
 * side -> out: RGBA rows as the DNG stores them (scan order), *pw x *ph;
 * ftw_text: "orientation=<n>\n", the EXIF orientation of the frame's turn
 * (its JPEG's and DNG's tag: how to show the rows). The resized copy is
 * kept for the next print at the same long_edge. ftw_look_end: the look
 * let go (0, also with none open). */
int ftw_look_begin(ftw* w, int frame, const unsigned char* head, size_t head_n,
                   size_t file_n, int long_edge);
int ftw_look_rows(ftw* w, int cleaned, const unsigned char* rows, size_t n);
int ftw_look_print(ftw* w, int cleaned, int long_edge, int* pw, int* ph);
int ftw_look_end(ftw* w);
/* A file's SHA-256 a piece at a time (the check before a render: the
 * raw is the one scan.json names; SubtleCrypto has no incremental
 * digest): ftw_sha256_begin starts one (one per ftw, an earlier one
 * dropped), ftw_sha256_update adds the next n bytes, ftw_sha256_end ->
 * out: {"sha256":"<64 hex>","bytes":N} (ftw_dng_end's form) and ends it.
 * 0, or -1 (none begun). */
int ftw_sha256_begin(ftw* w);
int ftw_sha256_update(ftw* w, const unsigned char* bytes, size_t n);
int ftw_sha256_end(ftw* w);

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
 * (ft_focusmap_base_source),"skipped", with a band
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
/* Rule 7's window score: pixels x0..x0+nx of a window scan's raw lines
 * (its .cal, .faul or NULL/0, .txt: px, x, bin; the band's lines only:
 * the page slices them), scored as ftw_sweep_add scores a crop -> out
 * {"sharp"} (null: none). Returns 0 or -1. */
int ftw_region_sharpness(ftw* w, const unsigned short* raw, size_t raw_n,
                         const unsigned short* cal, size_t cal_n,
                         const char* faul, size_t faul_n, const char* meta,
                         size_t meta_n, int x0, int nx);
/* The strip's measured frames (the page keeps their text as scan.json's
 * focus): load its text (NULL/0: none; other keys skipped) -> the frames
 * read; put one frame's result (its band's middle along, bucket, the
 * focus, the band's in-focus score) -> out:
 * the whole text, to keep.
 * Returns the count, 0 or -1. */
int ftw_focus_strip_load(ftw* w, const char* text, size_t n);
int ftw_focus_strip_put(ftw* w, int frame, double band_mm, int bucket,
                        double offset, double top);

/* ------------------------------------------------------------ focus map */

/* The focus map (specs 2026-11-14 and 2026-11-16, libft's
 * ft_focusmap): Sancho's focusmap.txt as the page read it (GET
 * /api/focusmap; NULL/0: empty). Returns its holder + bucket records,
 * or -1 (a corrupt text: the map emptied, error said). The page keeps
 * it in step: every line it PUTs comes from ftw_focusmap_peak or
 * ftw_edge_join, which change it here first. */
int ftw_focusmap_load(ftw* w, const char* text, size_t n);
/* the map's keys that are no holder type (old holder ids: read, kept,
 * never planned from or written), in order -> out: ["id",...]; their
 * count */
int ftw_focusmap_unknown(ftw* w);
/* What planning uses: the strip's holder type (ft_find_holder).
 * ftw_tasks refuses until this is set. */
int ftw_focusmap_use(ftw* w, const char* holder);
/* A focus search's result into the holder + bucket's history (rule 6,
 * ft_record_focusmap_peak): offset, crops, miss (|offset - the prior|),
 * width (measured k / the model's, 0 none), top (the band's in-focus
 * score, 0 none), date -> out: the peaks line, to PUT. */
int ftw_focusmap_peak(ftw* w, int bucket, double offset, int crops, double miss,
                      double width, double top, int date);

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

/* The calibration rule (b) at ppi x bin's bucket
 * (ft_needs_focus_calibration): -> out
 * {"bucket","results","median","dof95","warn"} (results: the focus
 * offsets measured there; warn 1: "focus calibration required at
 * <bucket>"; dof95 at the bucket, bin 1). */
int ftw_focus_calibration(ftw* w, double ppi, int bin);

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

/* The microcode step (setup spec Part C): the MICROCOD.3XX the user
 * picked (image, n bytes) checked as Sancho checks it (ft_check_microcode
 * on libft's known list) -> out: {"result":"ok"|"size"|"unknown",
 * "size":n,"sha256":"<hex>","entry":null|{"sha256","version","models"}}
 * (entry: the known file it is, for "ok" only). 0; the page refuses a
 * file that is not "ok" and never sends it. */
int ftw_microcode_check(ftw* w, const unsigned char* image, size_t n);

/* ---- the page's logic in C (qx_*.c), its texts out ---- */

/* a scan.json's text as found -> out: {"state","why","scan"}, read and
 * brought up to schema 4 (qx_scan_state) */
int ftw_scan_state(ftw* w, const char* text, size_t n);
/* a scan record's JSON text -> out: "" when it fits schema 4, else what
 * does not (qx_scan_check) */
int ftw_scan_check(ftw* w, const char* text, size_t n);

/* the review's reading of a job text (qx_job_text.c): whether the user's
 * edits built it (1) or not (0) */
int ftw_job_is_structural(ftw* w, const char* text, size_t n);
/* the frames two job texts differ in -> out: [numbers] */
int ftw_job_changed(ftw* w, const char* was, size_t was_n, const char* now,
                    size_t now_n);
/* the job text with the page's peeks: count pairs (frame, 0/1) at peeks,
 * default_peek for the other frames -> out: the text */
int ftw_job_with_peeks(ftw* w, const char* text, size_t n, const int* peeks,
                       int count, int default_peek);

/* dust.bin's bytes checked and laid out for the page's shaders
 * (qx_dust_model.c) -> out: part 0 the layout's JSON, part 1 the packed
 * weights (float32s). -1 when the file is refused, saying why. */
int ftw_dust_model(ftw* w, const unsigned char* bytes, size_t n, int part);

/* the review's keyboard presets (qx_keymap.c) -> out: their JSON */
int ftw_keymaps(ftw* w);

/* a library.json's text as found -> out: {"state","why","schema"}
 * (qx_library.c); a new library's library.json -> out: its text */
int ftw_library_state(ftw* w, const char* text, size_t n);
int ftw_library_new(ftw* w);

/* the review's large view (qx_view.c): count numbers, a qx_view_input's
 * fields in order (QX_VIEW_INPUTS) -> out: a qx_view as QX_VIEW_NUMBERS
 * doubles (qx_view_write's order), little-endian. -1: not that count. */
int ftw_view(ftw* w, const double* numbers, int count);

/* the page's words from the engine's results (qx_texts.c).
 * dng_text: words (a JSON object) and the page's clock (count fields:
 * year, month, day, hours, minutes, seconds) -> out: {"description",
 * "date"}, a DNG's ImageDescription and DateTime */
int ftw_dng_text(ftw* w, const char* words, size_t n, const int* clock,
                 int count);
/* the clock's day, YYYYMMDD (the focus map's date); -1 on a bad clock */
int ftw_day(ftw* w, const int* clock, int count);
/* an edge result (ftw_edge_lines' JSON) for the task what -> out:
 * {"said": [warnings], "marks": [the strip's marks]} */
int ftw_edge_said(ftw* w, const char* what, size_t what_n, const char* result,
                  size_t n);
/* ftw_focus_calibration's JSON, is_edge 1 for rule a -> out: the
 * warning ("" none) */
int ftw_calibration_said(ftw* w, const char* result, size_t n, int is_edge);
/* ftw_frames_redetect's JSON -> out: the note ("" none) */
int ftw_redetect_said(ftw* w, const char* result, size_t n);
/* Sancho's focus map (text, n 0: none) loaded (unreadable: empty) and
 * its status (JSON, "null": none) -> out: the warning ("" none) */
int ftw_focusmap_boot(ftw* w, const char* text, size_t n, const char* status,
                      size_t status_n);
/* ftw_holder_decide with the code an END record's text names -> out: its
 * JSON, or null when the text names none */
int ftw_holder_decide_end(ftw* w, const char* choice, size_t choice_n,
                          const char* end, size_t n);
/* ftw_resolutions with each resolution's button: "html" and "title"; why
 * ("" none): why the Dmax could not be measured */
int ftw_resolution_buttons(ftw* w, const double* ppi, int n, const char* why,
                           size_t why_n);

/* dust removal on a frame of columns x rows pixels at ppi, for the
 * network of widths (count of them: the dust model's 5 channels per
 * level) -> out: its plan's JSON (qx_dust_plan.c); count 0: only whether
 * the frame is taken (out empty). -1 with the refusal. */
int ftw_dust_plan(ftw* w, int columns, int rows, double ppi, const int* widths,
                  int count);

/* the update's view (qx_words_update_view): Sancho's status (JSON text)
 * and the version it runs when another than the page's ("" none) -> out:
 * its JSON */
int ftw_update_view(ftw* w, const char* status, size_t n, const char* running);
/* the microcode's words (qx_words.h): Sancho's GET /setup/microcode
 * answer; a POST's HTTP status and answer; a picked file (image, n bytes,
 * checked as ftw_microcode_check checks it) and its name -> out: JSON */
int ftw_microcode_status(ftw* w, const char* status, size_t n);
int ftw_microcode_sent(ftw* w, int http_status, const char* answer, size_t n);
int ftw_microcode_picked(ftw* w, const unsigned char* image, size_t n,
                         const char* name);
/* a spool's last bytes (tail, n) -> 1 when the record that ends it is
 * the END of crop 0, else 0 (qx_spool_ends_whole) */
int ftw_spool_ends_whole(ftw* w, const unsigned char* tail, size_t n);
/* ftw_text's key=value lines as JSON (qx_fields_json) -> out (what out
 * held is gone: read it first). ftw_text stays as it is. */
int ftw_text_fields(ftw* w);

/* the library as the page shows it (qx_library_view.c): each takes the
 * page's JSON text -> out: its JSON text (qx_library_view.h says which);
 * -1 when the text is not JSON */
int ftw_library_view_words(ftw* w, const char* text, size_t n);
int ftw_library_view_look(ftw* w, const char* text, size_t n);
int ftw_library_view_tiles(ftw* w, const char* text, size_t n);
int ftw_library_view_frame(ftw* w, const char* text, size_t n);
int ftw_library_view_editor(ftw* w, const char* text, size_t n);
int ftw_library_view_fit(ftw* w, const char* text, size_t n);
int ftw_library_view_canvas(ftw* w, const char* text, size_t n);
int ftw_library_view_merge(ftw* w, const char* text, size_t n);
int ftw_library_view_name(ftw* w, const char* text, size_t n);

/* the review's planning of its windows (qx_plan.c). planFrames: the
 * plan from the page's frames ({frames, planned, some, ppi, scan_ppi,
 * px, peek, peek_on}) -> out: the plan's job text ("": nothing to plan),
 * the windows' count; planDofs (the preview's .txt) -> out: {n: dof} */
int ftw_plan_frames(ftw* w, const char* text, size_t n);
int ftw_plan_dofs(ftw* w, const char* preview_txt, size_t n);
/* one task to post (qx_plan_task) -> out: null or its record */
int ftw_plan_task(ftw* w, const char* text, size_t n);
/* a window's crop band (um) -> out: {y0, ny, x0, nx}, its lines and
 * pixels in the window */
int ftw_search_band(ftw* w, double ppi, double bin, double window_x,
                    double window_y, double crop_x, double crop_y,
                    double crop_w, double crop_h);
/* the crops so far ([[offset, score|null]]) into the sweep, anew */
int ftw_sweep_replay(ftw* w, const char* text, size_t n);
/* rule 7 after a window: the crops replayed, the band's score (NaN:
 * none) checked against them -> out: {say, peak, top, width, crops} */
int ftw_search_check(ftw* w, double ppi, double bin, double score,
                     const char* sharp, size_t sharp_n, const char* found,
                     size_t found_n, const char* what, size_t what_n);
/* the focus search's answer: ftw_search_decide's, with its offset, half
 * DOF, focus record and message (qx_plan_answer) */
int ftw_search_answer(ftw* w, double ppi, double bin, double centre,
                      double width, double reference, double typical, int lean,
                      double dof, const char* what, size_t what_n);
/* a frame's file bases in the order tried -> out: {names, full} */
int ftw_frame_names(ftw* w, double frame);
/* where a frame splits (qx_plan_split_cut) -> out: the line */
int ftw_split_cut(ftw* w, double x, double width, double cut, double tap_frame,
                  double tap_x, double frame);

/* the open scan's record (qx_scan_record.c) -> out: a new scan's record
 * from the landing's choices (args JSON); its frames (JSON) after a
 * change (JSON {op, ...}); the page's maps read back from its frames; a
 * frame's JPEG record (args JSON) */
int ftw_scan_new(ftw* w, const char* args, size_t n);
int ftw_scan_change(ftw* w, const char* frames, size_t frames_n,
                    const char* change, size_t change_n);
int ftw_scan_decode(ftw* w, const char* frames, size_t n);
int ftw_scan_out(ftw* w, const char* args, size_t n);
/* the print from a scan's record (JSON): its stock, paper, and each
 * frame's clicks, turn and name, as the page set them one call each */
int ftw_print_from(ftw* w, const char* scan, size_t n);

/* the review's queue (qx_queue.c): call (its name, NUL after it) on text
 * (JSON) -> out: the answer's JSON; -1 when refused, saying why */
int ftw_queue(ftw* w, const char* call, size_t call_n, const char* text,
              size_t n);

#endif
