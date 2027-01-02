#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
libm='(exp|exp2|expm1|log|log2|log10|log1p|pow|sqrt|cbrt|ceil|floor|round|lround|trunc|rint|lrint|nearbyint|fabs|fmin|fmax|fmod|sin|cos|sincos|tan|atan|atan2)f?'
memory='mem(cpy|set|move|cmp|chr)'
clang_memcmp_equality='bcmp'
text_without_state='strlen|strcmp|strncmp'
native_stack_protector='__stack_chk_fail'
fortify_source_memory='__mem(cpy|set|move)_chk'
allowed="$memory|$clang_memcmp_equality|$text_without_state|$libm|$native_stack_protector|$fortify_source_memory"
[ -n "$PURITY_SCANNER_ALLOW" ] && allowed="$allowed|$PURITY_SCANNER_ALLOW"
defined_by_scanner_tier="${TMPDIR:-/tmp}/purity_scanner.$$"
nm --defined-only "$@" | awk 'NF == 3 { print $3 }' | LC_ALL=C sort -u > "$defined_by_scanner_tier"
forbidden=$(nm -uA "$@" | sed -n -E 's/^(.*): +[A-Za-z] ([^ ]+)$/\1 \2/p' |
  grep -Ev " ($allowed)$" | LC_ALL=C sort -u |
  awk 'NR == FNR { defined[$1]; next }
    !($2 in defined) { names[$1] = names[$1] " " $2 }
    END {
      for(object in names)
        print "purity-scanner: forbidden imports in " object ":" names[object]
    }' "$defined_by_scanner_tier" -)
bad=0
[ -n "$forbidden" ] && { echo "$forbidden"; bad=1; }
rm -f "$defined_by_scanner_tier"
[ $bad = 0 ] && echo "purity-scanner: $* use no heap, files, stdio, clock or exit"
exit $bad
