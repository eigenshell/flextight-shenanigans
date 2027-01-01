/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_FRAME_LABEL_H
#define QX_FRAME_LABEL_H

#include "ft_text.h"
#include "qx_json.h"

const qx_json* qx_frame_label_or_null(const qx_json* labels_by_n,
                                      const qx_json* n);

void qx_frame_label_write(const qx_json* labels_by_n, const qx_json* n,
                          ft_text_buffer* out);

void qx_frame_label_write_list(const qx_json* labels_by_n,
                               const qx_json* frames, ft_text_buffer* out);

void qx_frame_label_write_all(const qx_json* scan, ft_text_buffer* out);

#endif
