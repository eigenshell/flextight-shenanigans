#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
layer_prefixes=$1
shift
unprefixed=$(nm -A -g --defined-only "$@" 2>/dev/null |
             awk 'NF == 3 { print $3 " in " $1 }' |
             grep -vE "^($layer_prefixes)" |
             sed 's/:[0-9a-f]*$//' |
             sort -u)
if [ -n "$unprefixed" ]; then
    echo "prefix: public names carry their layer's prefix ($layer_prefixes);"
    echo "make each of these static or give it the prefix:"
    echo "$unprefixed" | sed 's/^/  /'
    exit 1
fi
echo "prefix: every public name starts with $layer_prefixes"
