/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef QX_LIBRARY_VIEW_H
#define QX_LIBRARY_VIEW_H

#include <stddef.h>

#include "ft.h"

#define QX_LIBRARY_VIEW_NO_API                                               \
  "this browser cannot keep a library: it has no folder write API (the "     \
  "browser feature that lets a page read and write a folder you pick). Use " \
  "Chrome, Edge, or Chrome on Android"

char* qx_library_view_words(const char* page_json, size_t page_json_bytes,
                            ft_err* error);

char* qx_library_view_look(const char* page_json, size_t page_json_bytes,
                           ft_err* error);

char* qx_library_view_tiles(const char* page_json, size_t page_json_bytes,
                            ft_err* error);

char* qx_library_view_frame(const char* page_json, size_t page_json_bytes,
                            ft_err* error);

char* qx_library_view_editor(const char* page_json, size_t page_json_bytes,
                             ft_err* error);

char* qx_library_view_fit(const char* page_json, size_t page_json_bytes,
                          ft_err* error);

char* qx_library_view_canvas(const char* page_json, size_t page_json_bytes,
                             ft_err* error);

char* qx_library_view_merge(const char* page_json, size_t page_json_bytes,
                            ft_err* error);

char* qx_library_view_name(const char* page_json, size_t page_json_bytes,
                           ft_err* error);

#endif
