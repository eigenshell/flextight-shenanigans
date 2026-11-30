#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The scanner tier: the libft units Sancho links (SCANNER in sources.mk).
# Sancho will run bare-metal on the RP2350: no heap to speak of, no file
# system, no clock, no process to exit. So their objects may import only:
#   - libm (the same list as purity.sh)
#   - mem*, strlen, strcmp, strncmp: no state, no allocation; also bcmp,
#     which clang emits for memcmp(...) == 0
#   - each other: any symbol one of the checked objects defines. A
#     scanner unit that calls a libft unit outside the tier fails.
#   - __stack_chk_fail, the native stack protector, and __mem*_chk,
#     mem* under _FORTIFY_SOURCE (Ubuntu's default)
# never malloc, calloc, realloc or free, FILE or other stdio functions
# (fopen, fread, printf, sscanf, ...), time() or exit().
#
# The one exception, by object name (the allow-list):
#   ft.o may import vsnprintf (and __vsnprintf_chk, its _FORTIFY_SOURCE
#   name): ft_fail formats its message into the caller's ft_err buffer.
#   No heap and no stream, but stdio all the same. Follow-up: the
#   bare-metal build needs a vsnprintf (its libc's, or a small one of its
#   own) before Sancho runs there.
# Reads Linux/ELF `nm` output.
# Usage: sh test/purity_scanner.sh file.o...
libm='(exp|exp2|expm1|log|log2|log10|log1p|pow|sqrt|cbrt|ceil|floor|round|lround|trunc|rint|lrint|nearbyint|fabs|fmin|fmax|fmod|sin|cos|sincos|tan|atan|atan2)f?'
allowed="mem(cpy|set|move|cmp|chr)|bcmp|strlen|strcmp|strncmp|$libm|__stack_chk_fail|__mem(cpy|set|move)_chk"
# a caller's own extra imports, an ERE alternation in
# PURITY_SCANNER_ALLOW: Sancho's core passes its seams and snprintf
# (sancho/test/purity_core.sh). libft passes none.
[ -n "$PURITY_SCANNER_ALLOW" ] && allowed="$allowed|$PURITY_SCANNER_ALLOW"
defined="${TMPDIR:-/tmp}/purity_scanner.$$"
nm --defined-only "$@" | awk 'NF == 3 { print $3 }' | LC_ALL=C sort -u > "$defined"
bad=0
for object in "$@"; do
  object_allowed=$allowed
  case ${object##*/} in
    ft.o) object_allowed="$allowed|vsnprintf|__vsnprintf_chk" ;;
  esac
  forbidden=$(nm -u "$object" | awk 'NF == 2 { print $2 }' |
              grep -Ev "^($object_allowed)$" | LC_ALL=C sort -u |
              LC_ALL=C comm -23 - "$defined")
  if [ -n "$forbidden" ]; then
    echo "purity-scanner: forbidden imports in $object:" $forbidden
    bad=1
  fi
done
rm -f "$defined"
[ $bad = 0 ] && echo "purity-scanner: $* use no heap, files, stdio, clock or exit (ft.o: vsnprintf)"
exit $bad
