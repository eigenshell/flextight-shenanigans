#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The one exception, by object name (the allow-list):
#   ft.o may import vsnprintf (and __vsnprintf_chk, its _FORTIFY_SOURCE
#   name): ft_fail formats its message into the caller's ft_err buffer.
#   No heap and no stream, but stdio all the same. Follow-up: the
#   bare-metal build needs a vsnprintf (its libc's, or a small one of its
#   own) before Sancho runs there.
libm='(exp|exp2|expm1|log|log2|log10|log1p|pow|sqrt|cbrt|ceil|floor|round|lround|trunc|rint|lrint|nearbyint|fabs|fmin|fmax|fmod|sin|cos|sincos|tan|atan|atan2)f?'
memory='mem(cpy|set|move|cmp|chr)'
clang_memcmp_equality='bcmp'
text_without_state='strlen|strcmp|strncmp'
native_stack_protector='__stack_chk_fail'
fortify_source_memory='__mem(cpy|set|move)_chk'
allowed="$memory|$clang_memcmp_equality|$text_without_state|$libm|$native_stack_protector|$fortify_source_memory"
[ -n "$PURITY_SCANNER_ALLOW" ] && allowed="$allowed|$PURITY_SCANNER_ALLOW"
ft_fail_formatting='vsnprintf|__vsnprintf_chk'
defined_by_scanner_tier="${TMPDIR:-/tmp}/purity_scanner.$$"
nm --defined-only "$@" | awk 'NF == 3 { print $3 }' | LC_ALL=C sort -u > "$defined_by_scanner_tier"
bad=0
for object in "$@"; do
  object_allowed=$allowed
  case ${object##*/} in
    ft.o) object_allowed="$allowed|$ft_fail_formatting" ;;
  esac
  forbidden=$(nm -u "$object" | awk 'NF == 2 { print $2 }' |
              grep -Ev "^($object_allowed)$" | LC_ALL=C sort -u |
              LC_ALL=C comm -23 - "$defined_by_scanner_tier")
  if [ -n "$forbidden" ]; then
    echo "purity-scanner: forbidden imports in $object:" $forbidden
    bad=1
  fi
done
rm -f "$defined_by_scanner_tier"
[ $bad = 0 ] && echo "purity-scanner: $* use no heap, files, stdio, clock or exit (ft.o: vsnprintf)"
exit $bad
