/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef FILE_REPLY_WINDOWS_H
#define FILE_REPLY_WINDOWS_H

#include "sc_api_reply.h"

void file_reply_windows_no_store(sc_api_reply* reply, const char* path);

void file_reply_windows_static(sc_api_reply* reply, const char* path,
                               const char* if_none_match);

#endif
