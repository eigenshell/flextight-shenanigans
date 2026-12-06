#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
component=$1
shift
definers=
while [ $# -gt 0 ] && [ "$1" != -- ]; do
  definers="$definers $1"
  shift
done
shift
[ $# -gt 0 ] || { echo "contract: $component: no objects"; exit 2; }
seam_names_declared_in() {
  sed -n -E \
    's/^[^#/* ].*[ *]((g_)?(io|sc_lock|sc_thread)_[a-z0-9_]+)[(;].*/\1/p' \
    "$@" | LC_ALL=C sort -u | paste -sd '|' -
}
core_seams=$(seam_names_declared_in ../ftio/io_scsi.h core/sc_thread.h)
thread_seams=$(seam_names_declared_in core/sc_thread.h)
[ -n "$core_seams" ] && [ -n "$thread_seams" ] ||
  { echo "contract: no seams read"; exit 2; }
snprintf_or_its_fortify_name='(__)?v?snprintf(_chk)?'
request_head_and_numbers='strchr|strtoull'
mbedtls_for_websocket_accept_key='(mbedtls|psa)_[a-z0-9_]+'
mbedtls_for_tls='(mbedtls|psa)_[a-z0-9_]+'
got_of_mbedtls_callbacks_taken_by_address='_GLOBAL_OFFSET_TABLE_'
manifest_lines='strchr'
mbedtls_psa_for_update_signature='psa_[a-z0-9_]+'
pthreads_and_clock='pthread_[a-z0-9_]+|clock_gettime'
fprintf_or_the_fwrite_it_becomes='(__)?fprintf(_chk)?|fwrite'
fibers_and_a_loud_abort="sc_fiber_[a-z0-9_]+|$fprintf_or_the_fwrite_it_becomes|stderr|abort"
case $component in
  core)
    extra="$core_seams|$snprintf_or_its_fortify_name"
    says="past libft's rules only the seams and snprintf" ;;
  api)
    extra="$core_seams|$snprintf_or_its_fortify_name|$request_head_and_numbers|$mbedtls_for_websocket_accept_key"
    says="past libft's rules only the seams, snprintf, strchr,"
    says="$says strtoull and mbedTLS" ;;
  setup)
    extra=
    says="nothing past libft's rules" ;;
  update)
    extra="$manifest_lines|$mbedtls_psa_for_update_signature"
    says="past libft's rules only strchr and mbedTLS's PSA" ;;
  app)
    extra="$core_seams|$snprintf_or_its_fortify_name|$request_head_and_numbers|malloc|free|$mbedtls_for_tls|$got_of_mbedtls_callbacks_taken_by_address"
    says="past libft's rules only the seams, snprintf, strchr,"
    says="$says strtoull, malloc, free and mbedTLS" ;;
  posix)
    extra="$pthreads_and_clock"
    says="past libft's rules only pthreads and clock_gettime, and"
    says="$says defines only sc_thread.h's names" ;;
  browser)
    extra="$fibers_and_a_loud_abort"
    says="past libft's rules only sc_fiber.h, fprintf to stderr and abort,"
    says="$says and defines only sc_thread.h's names" ;;
  *) echo "contract: $component has none"; exit 2 ;;
esac
importable_names=$(nm -g --defined-only $definers | awk 'NF == 3 { print $3 }' |
        LC_ALL=C sort -u | paste -sd '|' -)
[ -n "$extra" ] && importable_names="${importable_names:+$importable_names|}$extra"
out=$(PURITY_SCANNER_ALLOW="$importable_names" sh ../libft/test/purity_scanner.sh "$@")
status=$?
if [ $status != 0 ]; then
  echo "$out" | sed "s/^purity-scanner:/contract ($component):/"
fi
if [ "$component" = posix ] || [ "$component" = browser ]; then
  for object in "$@"; do
    more=$(nm -g --defined-only "$object" | awk 'NF == 3 { print $3 }' |
           grep -Ev "^($thread_seams)$")
    if [ -n "$more" ]; then
      echo "contract ($component): $object defines" $more \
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
