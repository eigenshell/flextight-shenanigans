/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdarg.h>
#include <stdio.h>

#include "sc_internal.h"

void sc_say(const sc_message_target* message, sc_message_stream stream,
            const char* format, ...) {
  if(message == NULL || message->function == NULL) return;
  char text[SC_SAY_TEXT_ON_THE_STACK_BYTES_LONGER_IS_CUT];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  message->function(message->context, stream, text);
}
