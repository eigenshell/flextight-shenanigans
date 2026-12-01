#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
layer_rank() { case $1 in core) echo 0;; codec|science) echo 1;; plan) echo 2;; *) echo 9;; esac; }
component_of_header() { for d in core codec science plan; do [ -f "$d/$1" ] && { echo $d; return; }; done; echo not_libft; }
included_header_names() {
  sed -n -E 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]([^">]*)[">].*/\1/p' "$1"
}
bad=0
for f in core/*.[ch] codec/*.[ch] science/*.[ch] plan/*.[ch] \
    test/*.[ch] test/*/*.[ch]; do
  [ -f "$f" ] || continue
  for h in $(included_header_names "$f"); do
    case $h in */*) ;; *) continue;; esac
    [ "$(component_of_header "${h##*/}")" = not_libft ] && continue
    echo "layering: $f includes $h (a libft header by path)"; bad=1
  done
done
for d in core codec science plan; do
  for f in $d/*.c $d/*.h; do
    [ -f "$f" ] || continue
    for h in $(included_header_names "$f"); do
      case $h in */*) continue;; esac
      header_component=$(component_of_header "$h")
      [ "$header_component" = not_libft ] && continue
      [ "$header_component" = "$d" ] && continue
      file_rank=$(layer_rank $d); header_rank=$(layer_rank $header_component)
      if [ "$header_rank" -ge "$file_rank" ]; then echo "layering: $f includes $header_component/$h"; bad=1; fi
    done
  done
done
[ $bad = 0 ] && echo "layering: ok"
exit $bad
