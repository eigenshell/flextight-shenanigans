#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Sancho's layering, the style of libft/test/layering.sh: one folder per
# component, and a file includes headers of its own component or of one
# below it:
#   core    nothing else: the bottom (with the platform seams' headers)
#   posix   core (it gives core's sc_thread.h on pthreads)
#   api     core
#   setup   core (sc_flash.h)
#   update  core (sc_flash.h)
#   server  core, api, setup, update (ftwebd: a Linux host program)
#   pico    core, api, setup, update, and of server outputs.h only (the
#           data ring and progress lines, compiled into the Pico too)
# So nothing includes server or pico but themselves (and that one
# outputs.h). Of libft, the portable components (core, posix, api,
# setup, update) include core only, server and pico core and science.
# Of ftio, the portable ones io_scsi.h only (the SCSI seam a bare-metal
# port provides), never io_host.h. A Sancho, libft or ftio header is
# named bare (the -I dirs find it): a path would dodge the check, so it
# fails; a test's helpers are named by their test/ path (test/ftest.h,
# test/flash_ram.h). A component's tests (<component>/test/) follow its
# rules. sc_version.h is made by each build (server/'s, the Pico's), no
# component's.
# Usage: sh test/layering.sh [root]   (from sancho/; root holds the files
# checked, default .; test/bad is the check's own negative sample)
root=${1:-.}
components="core posix api setup update server pico"
libft_dirs="core codec science plan"
# (sh has no locals: each function's loop variable is its own)
# where NAME: the component whose folder holds header NAME, or none
where() {
  for wc in $components; do [ -f "$wc/$1" ] && { echo $wc; return; }; done
  echo none
}
# libft_where NAME: libft's component holding header NAME, or none
libft_where() {
  for wd in $libft_dirs; do
    [ -f "../libft/$wd/$1" ] && { echo $wd; return; }
  done
  echo none
}
# may COMPONENT: the components it may include
may() {
  case $1 in
    core) echo core ;;
    posix | api | setup | update) echo "$1 core" ;;
    server | pico) echo "$1 core api setup update" ;;
  esac
}
# portable COMPONENT: true for the ones that run on the Pico as they are
portable() { case $1 in server | pico) return 1 ;; *) return 0 ;; esac; }
# ours PATH: true when PATH names a Sancho, libft or ftio file
ours() {
  [ -f "$1" ] || [ -f "../$1" ] || [ -f "../libft/$1" ] || [ -f "../ftio/$1" ] \
    && return 0
  for oc in $components; do [ -f "$oc/$1" ] && return 0; done
  for od in $libft_dirs; do [ -f "../libft/$od/$1" ] && return 0; done
  return 1
}
# incs FILE: every #include's name, "" or <>, whatever the spacing
incs() {
  sed -n -E 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]([^">]*)[">].*/\1/p' "$1"
}
bad=0
for c in $components; do
  for f in "$root/$c"/*.[ch] "$root/$c"/test/*.[ch]; do
    [ -f "$f" ] || continue
    name=${f#"$root"/}
    for h in $(incs "$f"); do
      # by path: a .. anywhere, or a path to one of our files
      case $h in
        test/*) continue ;;
        */*)
          case $h in
            *..*) ;;
            *) ours "$h" || continue ;;
          esac
          echo "layering: $name includes $h (by path)"; bad=1; continue ;;
      esac
      [ "$h" = sc_version.h ] && continue
      hc=$(where "$h")
      if [ "$hc" != none ]; then
        case " $(may $c) " in
          *" $hc "*) ;;
          *)
            if [ $c != pico ] || [ "$hc/$h" != server/outputs.h ]; then
              echo "layering: $name includes $hc/$h ($c: $(may $c) only)"; bad=1
            fi ;;
        esac
        continue
      fi
      hl=$(libft_where "$h")
      if [ "$hl" != none ]; then
        case $hl in
          core) ;;
          science)
            if portable $c; then
              echo "layering: $name includes $hl/$h ($c: libft's core only)"
              bad=1
            fi ;;
          *) echo "layering: $name includes $hl/$h (libft's core and science only)"; bad=1 ;;
        esac
        continue
      fi
      if [ -f "../ftio/$h" ] && [ "$h" != io_scsi.h ] && portable $c; then
        echo "layering: $name includes $h ($c: of ftio, io_scsi.h only)"; bad=1
      fi
    done
  done
done
[ $bad = 0 ] && echo "layering: ok"
exit $bad
