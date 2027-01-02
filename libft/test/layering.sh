#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set_layer_rank() { case $1 in core) layer_rank=0;; codec|science) layer_rank=1;; plan) layer_rank=2;; esac; }
set_component_of_header() {
  for component in core codec science plan; do [ -f "$component/$1" ] && return; done
  component=not_libft
}
bad=0
while read -r f h; do
  set_component_of_header "${h##*/}"
  [ $component = not_libft ] && continue
  case $h in */*) echo "layering: $f includes $h (a libft header by path)"; bad=1; continue;; esac
  d=${f%%/*}
  [ "$d" = test ] && continue
  [ "$d" = $component ] && continue
  set_layer_rank "$d"; file_rank=$layer_rank
  set_layer_rank $component
  if [ $layer_rank -ge $file_rank ]; then echo "layering: $f includes $component/$h"; bad=1; fi
done <<EOF
$(sh test/list_includes.sh core/*.[ch] codec/*.[ch] science/*.[ch] plan/*.[ch] test/*.[ch] test/*/*.[ch])
EOF
[ $bad = 0 ] && echo "layering: ok"
exit $bad
