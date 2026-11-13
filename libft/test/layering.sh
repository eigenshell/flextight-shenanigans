#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# libft's layering: a file includes headers from its own component or a
# lower one; codec and science are siblings (neither includes the other);
# sancho includes only core, and of ftio only io_scsi.h; sancho/server, a
# host program, core and science (its own rule below). A libft header is
# always named bare (the -I dirs find it): a path ("../science/x.h") would
# dodge the check, so it fails. Usage: sh test/layering.sh (from libft/)
rank() { case $1 in core) echo 0;; codec|science) echo 1;; plan) echo 2;; host) echo 3;; *) echo 9;; esac; }
where() { for d in core codec science plan host; do [ -f "$d/$1" ] && { echo $d; return; }; done; echo none; }
# incs FILE: every #include's name, "" or <>, whatever the spacing
incs() {
  sed -n -E 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]([^">]*)[">].*/\1/p' "$1"
}
bad=0
# by path: any libft header named with a / (in libft, its tests, sancho)
for f in core/*.[ch] codec/*.[ch] science/*.[ch] plan/*.[ch] host/*.[ch] \
    test/*.[ch] test/*/*.[ch] ../sancho/*.[ch] ../sancho/server/*.[ch]; do
  [ -f "$f" ] || continue
  for h in $(incs "$f"); do
    case $h in */*) ;; *) continue;; esac
    [ "$(where "${h##*/}")" = none ] && continue
    echo "layering: $f includes $h (a libft header by path)"; bad=1
  done
done
for d in core codec science plan host; do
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
# sancho: libft's core only (ftio's and its own headers are not libft's)
for f in ../sancho/*.c ../sancho/*.h; do
  [ -f "$f" ] || continue
  for h in $(incs "$f"); do
    case $h in */*) continue;; esac
    hd=$(where "$h"); [ "$hd" = none ] || [ "$hd" = core ] && continue
    echo "layering: $f includes $hd/$h (sancho: core only)"; bad=1
  done
done
# sancho's library: of ftio, the SCSI seam only (io_scsi.h: what a
# bare-metal port provides), never the host's utilities (io_host.h)
for f in ../sancho/*.c ../sancho/*.h; do
  [ -f "$f" ] || continue
  for h in $(incs "$f"); do
    case ${h##*/} in io_host.h) ;; *) continue;; esac
    echo "layering: $f includes $h (sancho: io_scsi.h only, not io_host.h)"; bad=1
  done
done
# sancho/server (ftwebd) is not scanner code: a host program on the
# scanner's PC or the Pi, beside Sancho, not inside it. So the core-only
# rule above deliberately leaves it out, and it gets its own: core and
# science, what it uses today (the job and focus files, strip.print's
# emulsions). codec, plan and host stay out until it needs them.
for f in ../sancho/server/*.c ../sancho/server/*.h; do
  [ -f "$f" ] || continue
  for h in $(incs "$f"); do
    case $h in */*) continue;; esac
    hd=$(where "$h")
    case $hd in none|core|science) continue;; esac
    echo "layering: $f includes $hd/$h (sancho/server: core and science only)"; bad=1
  done
done
[ $bad = 0 ] && echo "layering: ok"
exit $bad
