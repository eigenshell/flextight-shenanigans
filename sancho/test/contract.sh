#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# What each portable component's objects may import, read with nm. They
# run where libft's scanner tier runs, bare-metal on the RP2350: no heap
# to speak of, no file system, no stdio streams, no clock, no process to
# exit. So they follow that tier's rules (libft/test/purity_scanner.sh:
# libm, mem*, strlen, strcmp, strncmp) and may import what libft's
# scanner tier and core define, their own component's names, and only:
#   core    its seams, the names ftio's io_scsi.h and core's sc_thread.h
#           declare: each platform gives them (ftio/io_scsi_posix.c and
#           posix/sc_thread.c on Linux, pico/io_scsi_pico.c and
#           pico/sc_thread_pico.c on the Pico); snprintf and vsnprintf:
#           text formatted into the caller's buffer, as libft's ft.o may
#           vsnprintf (sc_say, the queue's and the window's messages)
#   api     core's, and strchr and strtoull (a request's head and
#           numbers); mbedtls_* and psa_* (sc_ws's accept key: SHA-1 and
#           base64 on mbedTLS, which the Pico links for its TLS)
#   setup   nothing more: its flash is a struct of calls (sc_flash.h)
#   update  strchr (the manifest's lines); psa_* (SHA-256 and the
#           signature check on mbedTLS's PSA, sc_update_psa.c)
#   posix   pthread_* and clock_gettime: it is sc_thread.h on pthreads,
#           Linux only. It also defines only what sc_thread.h declares:
#           a name more would be a seam the Pico does not give.
# server and pico are platforms: they may call what their system has
# (layering.sh still says what they include).
# Usage: sh test/contract.sh component definer... -- file.o...
# (from sancho/; a definer is libft_scanner.a or a core object, whose
# names the objects may import; test/bad/ holds the check's negative
# samples)
component=$1
shift
definers=
while [ $# -gt 0 ] && [ "$1" != -- ]; do
  definers="$definers $1"
  shift
done
shift
[ $# -gt 0 ] || { echo "contract: $component: no objects"; exit 2; }
# the seams: names declared in the headers, functions and g_ variables
# declared (seams FILE...)
seams() {
  sed -n -E \
    's/^[^#/* ].*[ *]((g_)?(io|sc_lock|sc_thread)_[a-z0-9_]+)[(;].*/\1/p' \
    "$@" | LC_ALL=C sort -u | paste -sd '|' -
}
core_seams=$(seams ../ftio/io_scsi.h core/sc_thread.h)
thread_seams=$(seams core/sc_thread.h)
[ -n "$core_seams" ] && [ -n "$thread_seams" ] ||
  { echo "contract: no seams read"; exit 2; }
# their _FORTIFY_SOURCE names too
snprintf='(__)?v?snprintf(_chk)?'
case $component in
  core)
    extra="$core_seams|$snprintf"
    says="past libft's rules only the seams and snprintf" ;;
  api)
    extra="$core_seams|$snprintf|strchr|strtoull|(mbedtls|psa)_[a-z0-9_]+"
    says="past libft's rules only the seams, snprintf, strchr,"
    says="$says strtoull and mbedTLS" ;;
  setup)
    extra=
    says="nothing past libft's rules" ;;
  update)
    extra='strchr|psa_[a-z0-9_]+'
    says="past libft's rules only strchr and mbedTLS's PSA" ;;
  posix)
    extra='pthread_[a-z0-9_]+|clock_gettime'
    says="past libft's rules only pthreads and clock_gettime, and"
    says="$says defines only sc_thread.h's names" ;;
  *) echo "contract: $component has none"; exit 2 ;;
esac
# what the definers define, as names the objects may import
allow=$(nm -g --defined-only $definers | awk 'NF == 3 { print $3 }' |
        LC_ALL=C sort -u | paste -sd '|' -)
[ -n "$extra" ] && allow="${allow:+$allow|}$extra"
out=$(PURITY_SCANNER_ALLOW="$allow" sh ../libft/test/purity_scanner.sh "$@")
status=$?
if [ $status != 0 ]; then
  echo "$out" | sed "s/^purity-scanner:/contract ($component):/"
fi
if [ "$component" = posix ]; then
  for object in "$@"; do
    more=$(nm -g --defined-only "$object" | awk 'NF == 3 { print $3 }' |
           grep -Ev "^($thread_seams)$")
    if [ -n "$more" ]; then
      echo "contract (posix): $object defines" $more \
        "(sc_thread.h's names only)"
      status=1
    fi
  done
fi
objects=objects
[ $# = 1 ] && objects=object
[ $status = 0 ] &&
  echo "contract ($component): ok ($# $objects), imports $says"
exit $status
