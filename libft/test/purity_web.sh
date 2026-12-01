#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
streams='_IO_[a-z_]+|stdin|stdout|stderr|fopen(64)?|fdopen|freopen(64)?|fclose|fread|fwrite|fgets|fgetc|fputs|fputc|fprintf|vfprintf|fscanf|vfscanf|__isoc(99|23)_(v?f)?scanf|fflush|fseeko?(64)?|ftello?(64)?|feof|ferror|fileno|rewind|getc|putc|ungetc|setvbuf|tmpfile(64)?|printf|vprintf|puts|putchar|getchar|perror|__(v?f)?printf_chk|__fread_chk|__fgets_chk'
files='remove|rename|open(at)?(64)?|close|read|write|lseek(64)?|f?stat(64)?'
threads='pthread_[a-z_]+'
processes='fork|exec[a-z]*|system|popen'
signals='signal|sigaction|raise'
clocks='time|clock|clock_gettime|gettimeofday'
environment='getenv'
process_exit='exit'
forbidden_in_browser="$streams|$files|$threads|$processes|$signals|$clocks|$environment|$process_exit"
bad=$(nm -u "$@" | awk 'NF == 2 { print $2 }' |
      grep -E "^($forbidden_in_browser)$" |
      sort -u)
if [ -n "$bad" ]; then
    echo "purity-web: forbidden imports in $*:" $bad
    exit 1
fi
echo "purity-web: $* use no files, streams, processes or threads"
