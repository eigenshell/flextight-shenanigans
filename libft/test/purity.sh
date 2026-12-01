#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
libm_with_clang_lowered_names='(exp|exp2|expm1|log|log2|log10|log1p|pow|sqrt|cbrt|ceil|floor|round|lround|trunc|rint|lrint|nearbyint|fabs|fmin|fmax|fmod|sin|cos|sincos|tan|atan|atan2)f?'
memory='mem(cpy|set|move|cmp)'
text_parsers='strcmp|strlen|strtod|strchr'
native_stack_protector='__stack_chk_fail'
fortify_source_memory='__mem(cpy|set|move)_chk'
allowed="$memory|$text_parsers|$libm_with_clang_lowered_names|$native_stack_protector|$fortify_source_memory"
defined_by_checked_objects=$(nm --defined-only "$@" | awk 'NF == 3 { print $3 }' | sort -u)
bad=$(nm -u "$@" | awk 'NF == 2 { print $2 }' |
      grep -Ev "^($allowed)$" |
      sort -u | comm -23 - "$(printf '%s\n' "$defined_by_checked_objects" > "${TMPDIR:-/tmp}/purity.$$"; echo "${TMPDIR:-/tmp}/purity.$$")")
rm -f "${TMPDIR:-/tmp}/purity.$$"
if [ -n "$bad" ]; then
    echo "purity: forbidden imports in $*:" $bad
    exit 1
fi
echo "purity: $* call only libm, mem*, strcmp/strlen/strtod/strchr and libft"
