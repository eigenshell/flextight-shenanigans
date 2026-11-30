/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdarg.h>
#include <stdio.h>

#include "sc_internal.h"

void sc_say(sc_message_function* message, sc_message_stream stream,
            const char* format, ...) {
  if(message == NULL) return;
  char text[SC_MESSAGE_MAX];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  message(stream, text);
}
