#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# libft's layering: a file includes headers from its own component or a
# lower one; codec and science are siblings (neither includes the other).
# A libft header is always named bare (the -I dirs find it): a path
# ("../science/x.h") would dodge the check, so it fails. What Sancho may
# include of libft is sancho/test/layering.sh's, with Sancho's own rules.
# Usage: sh test/layering.sh (from libft/)
rank() { case $1 in core) echo 0;; codec|science) echo 1;; plan) echo 2;; *) echo 9;; esac; }
where() { for d in core codec science plan; do [ -f "$d/$1" ] && { echo $d; return; }; done; echo none; }
# incs FILE: every #include's name, "" or <>, whatever the spacing
incs() {
  sed -n -E 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]([^">]*)[">].*/\1/p' "$1"
}
bad=0
# by path: any libft header named with a / (in libft and its tests)
for f in core/*.[ch] codec/*.[ch] science/*.[ch] plan/*.[ch] \
    test/*.[ch] test/*/*.[ch]; do
  [ -f "$f" ] || continue
  for h in $(incs "$f"); do
    case $h in */*) ;; *) continue;; esac
    [ "$(where "${h##*/}")" = none ] && continue
    echo "layering: $f includes $h (a libft header by path)"; bad=1
  done
done
for d in core codec science plan; do
  for f in $d/*.c $d/*.h; do
    [ -f "$f" ] || continue
    for h in $(incs "$f"); do
      case $h in */*) continue;; esac   # by path: failed above
      hd=$(where "$h"); [ "$hd" = none ] && continue   # system / test / local non-libft header
      [ "$hd" = "$d" ] && continue
      rd=$(rank $d); rh=$(rank $hd)
      if [ "$rh" -ge "$rd" ]; then echo "layering: $f includes $hd/$h"; bad=1; fi
    done
  done
done
[ $bad = 0 ] && echo "layering: ok"
exit $bad
