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
# The tree itself: at the top only the Makefile, sources.mk, README.md
# and the components' folders (and test/, these checks); what make
# leaves there (libsancho.a, objects) is no file of the tree. And a
# header's name finds one file: no two components' headers (or two
# tests' helpers) share one, nor one with libft's or ftio's, or where
# below would pick one of them.
# Usage: sh test/layering.sh [root]   (from sancho/; root holds the files
# checked, default .; test/bad_tree is the check's own negative sample)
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
for t in "$root"/*; do
  [ -e "$t" ] || continue
  top=${t##*/}
  if [ -d "$t" ]; then
    case " $components test " in
      *" $top "*) ;;
      *) echo "layering: $top/ is no component ($components, test)"; bad=1 ;;
    esac
  else
    case $top in
      Makefile | sources.mk | README.md) ;;
      libsancho.a | scanner.syms | *.o | *.d) ;;
      *) echo "layering: $top sits at the top (Makefile, sources.mk, README.md)"
         bad=1 ;;
    esac
  fi
done
# the headers by the name an include gives: NAME, or test/NAME for a
# test's helper; one line each, "name path"
headers=$(for hc in $components; do
  for hf in "$root/$hc"/*.h; do
    [ -f "$hf" ] && echo "${hf##*/} $hc/${hf##*/}"
  done
  for hf in "$root/$hc"/test/*.h; do
    [ -f "$hf" ] && echo "test/${hf##*/} $hc/test/${hf##*/}"
  done
done)
# paths NAME: the files of that name
paths() { echo "$headers" | awk -v n="$1" '$1 == n { print $2 }'; }
names=$(echo "$headers" | awk 'NF == 2 { print $1 }' | LC_ALL=C sort)
for dn in $(echo "$names" | uniq -d); do
  echo "layering: two headers named $dn:" $(paths "$dn"); bad=1
done
for un in $(echo "$names" | uniq); do
  theirs=
  case $un in
    test/*) [ -f "../libft/$un" ] && theirs="libft's $un" ;;
    *)
      ul=$(libft_where "$un")
      [ "$ul" != none ] && theirs="libft's $ul/$un"
      [ -f "../ftio/$un" ] && theirs="ftio's $un" ;;
  esac
  if [ -n "$theirs" ]; then
    echo "layering:" $(paths "$un") "has the name of $theirs"; bad=1
  fi
done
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
