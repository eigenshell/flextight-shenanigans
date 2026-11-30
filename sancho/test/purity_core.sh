#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho's core (core/) by the scanner tier's rules (libft/test/
# purity_scanner.sh): it runs where that tier runs, bare-metal on the
# RP2350, so no heap, files, stdio streams, clock or exit. Past what the
# tier may import, a core object may call only:
#   - its seams, the names ftio's io_scsi.h and core's sc_thread.h
#     declare: each platform gives them (ftio/io_scsi_posix.c and
#     posix/sc_thread.c on Linux, pico/io_scsi_pico.c and
#     pico/sc_thread_pico.c on the Pico)
#   - snprintf and vsnprintf (and their _FORTIFY_SOURCE names): text
#     formatted into the caller's buffer, as libft's ft.o may vsnprintf
#     (sc_say, the queue's and the window's messages)
# and libft's scanner tier, passed first so what the core calls of it
# is defined (check-core proves it calls nothing else of libft).
# Usage: sh test/purity_core.sh libft_scanner.a file.o...   (from sancho/)
seams=$(sed -n -E \
  's/^[^#/* ].*[ *]((g_)?(io|sc_lock|sc_thread)_[a-z0-9_]+)[(;].*/\1/p' \
  ../ftio/io_scsi.h core/sc_thread.h | LC_ALL=C sort -u | paste -sd '|' -)
[ -n "$seams" ] || { echo "purity-core: no seams read"; exit 2; }
out=$(PURITY_SCANNER_ALLOW="$seams|(__)?v?snprintf(_chk)?" \
  sh ../libft/test/purity_scanner.sh "$@")
status=$?
if [ $status = 0 ]; then
  echo "purity-core: $(($# - 1)) core objects use no heap, files, stdio streams, clock or exit"
else
  echo "$out" | sed 's/^purity-scanner:/purity-core:/'
fi
exit $status
