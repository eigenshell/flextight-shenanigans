/* SPDX-License-Identifier: GPL-2.0-or-later */
/* qx_plan: the review's planning of a strip's windows (review.js): each
 * frame's size and peek for the plan, each frame's depth of field, each
 * window task's record as the page posts it, the focus search's answer
 * and its check after the window, and two small choices: a frame's free
 * file base and where a split cuts.
 *
 * Read as the page read its values: a value "truthy" as JS's ||, numbers
 * written into messages as JS's String (whole numbers here). The texts
 * returned are malloc'd (free them); NULL with error said (or "out of
 * memory"). */
#ifndef QX_PLAN_H
#define QX_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ft.h"

/* JS's ToInt32: what wasm makes of a number passed as an i32 */
int32_t qx_plan_to_int32(double number);

/* JS's Math.round: half up, -0.4 to -0 */
double qx_plan_round(double number);

/* the plan's arrays, one per frame of the job, in its order */
typedef struct qx_plan_sizes {
  /* each frame's share px on its long side (0: not planned) */
  double* px;
  /* each frame's peek (0/1: a focus peek before its window) */
  int32_t* peeks;
  /* frames in px and peeks */
  size_t count;
  /* "some" asked and no px above 0: nothing to plan */
  bool is_empty;
} qx_plan_sizes;

/* {"frames": [n], "planned": [n], "some": 0|1, "ppi": {n: ppi},
 * "scan_ppi", "px": [[ppi, px]], "peek": {n: 0|1}, "peek_on": 0|1}:
 * a planned frame's px is px's for its ppi (else the scan's), its peek
 * its own (else peek_on). 0, or -1 with error. */
int qx_plan_sizes_read(const char* text, size_t length, qx_plan_sizes* sizes,
                       ft_err* error);
void qx_plan_sizes_free(qx_plan_sizes* sizes);

/* The engine's job JSON (ftw_job_json) -> {"<n>": dof} for each frame in
 * a window (its group not 0). */
char* qx_plan_dofs(const char* job_json, size_t length, ft_err* error);

/* One of ftw_tasks' tasks to post: {"task", "open": [names of the open
 * tasks], "wins": [names of the windows done], "rescan", "dofs" (as
 * qx_plan_dofs), "asked": [the frames asked]} -> "null" when it is not
 * posted (a task of its name open; done and not a rescan), else
 * {"record": the page's task (its id to add), "say": "" or the message
 * of a focus from history, "focus": null or the scan's focus record,
 * "full": the message when the queue is full}. A rescan of a window done
 * takes the name <name>_g<k>, the first k free. */
char* qx_plan_task(const char* text, size_t length, ft_err* error);

/* A window's crop band (um: the window's ppi, bin, x and y; the crop's
 * x, y, w, h) -> {"y0","ny","x0","nx"}: its lines (12 / bin lines of
 * colour alignment as a margin each side) and pixels in the window. */
char* qx_plan_band(const double numbers[8], ft_err* error);

/* the crops' scores [[offset, score|null]] as the page has them */
typedef struct qx_plan_sharp {
  /* each crop's offset and score (NaN: none) */
  double* offsets;
  double* scores;
  /* crops */
  size_t count;
  /* the best score (none counted 0; no crop: -infinity) */
  double best;
} qx_plan_sharp;

/* 0, or -1 with error */
int qx_plan_sharp_read(const char* text, size_t length, qx_plan_sharp* sharp,
                       ft_err* error);
void qx_plan_sharp_free(qx_plan_sharp* sharp);

/* found's peak (the search's {peak, ...} as JSON) rounded: the window's
 * offset; NaN when it has none */
double qx_plan_found_offset(const char* found, size_t length);

/* Rule 7's check after the window: after (ftw_search_after's JSON, or
 * {"none":1}), the band's score, the crops' best score, found (the
 * search's result) and what (the frames, as said) -> {"peak", "top",
 * "width", "crops", "say"}: the check's result when it is trusted (its
 * offset within 2 DOF95, its score within half and twice the best
 * crop's), else found's; say "" or that the window was soft. */
char* qx_plan_after(const char* after, size_t after_length, double score,
                    double best, const char* found, size_t found_length,
                    const char* what, ft_err* error);

/* The focus search's answer: decide (ftw_search_decide's JSON) with
 * "offset" (the peak rounded), "half" (half the depth of field dof,
 * rounded; 0 without one), "focus" (the scan's focus record) and "say"
 * on a peak; "say" alone with none; as it is with a next crop. */
char* qx_plan_answer(const char* decide, size_t length, double dof, double ppi,
                     double bin, const char* what, ft_err* error);

/* A frame's file bases, in the order tried -> {"names": ["NN", "NN_2",
 * ... "NN_999"], "full": the message when all are taken} */
char* qx_plan_frame_names(double frame);

/* Where frame (x, width) splits: at cut (the hover's line) when inside
 * it, else at tap_x when the last tap (tap_frame) was on it, else its
 * middle */
double qx_plan_split_cut(double x, double width, double cut, double tap_frame,
                         double tap_x, double frame);

#endif
