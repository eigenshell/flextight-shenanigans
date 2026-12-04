#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
root=${1:-.}
components="core posix browser api setup update server pico"
libft_dirs="core codec science plan"
header_made_by_each_build=sc_version.h
server_header_pico_may_include=server/outputs.h
component_holding_header() {
  for holding_component in $components; do
    [ -f "$holding_component/$1" ] && { echo $holding_component; return; }
  done
  echo none
}
libft_component_holding_header() {
  for holding_libft_dir in $libft_dirs; do
    [ -f "../libft/$holding_libft_dir/$1" ] && { echo $holding_libft_dir; return; }
  done
  echo none
}
components_includable_by() {
  case $1 in
    core) echo core ;;
    posix | api | setup | update) echo "$1 core" ;;
    browser) echo "browser core" ;;
    server) echo "server core api setup update browser" ;;
    pico) echo "pico core api setup update" ;;
  esac
}
runs_on_pico_unchanged() { case $1 in server | pico) return 1 ;; *) return 0 ;; esac; }
names_sancho_libft_or_ftio_file() {
  [ -f "$1" ] || [ -f "../$1" ] || [ -f "../libft/$1" ] || [ -f "../ftio/$1" ] \
    && return 0
  for naming_component in $components; do
    [ -f "$naming_component/$1" ] && return 0
  done
  for naming_libft_dir in $libft_dirs; do
    [ -f "../libft/$naming_libft_dir/$1" ] && return 0
  done
  return 1
}
included_header_names() {
  sed -n -E 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]([^">]*)[">].*/\1/p' "$1"
}
bad=0
for t in "$root"/*; do
  [ -e "$t" ] || continue
  top=${t##*/}
  if [ -d "$t" ]; then
    case " $components test build " in
      *" $top "*) ;;
      *) echo "layering: $top/ is no component ($components, test, build)"; bad=1 ;;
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
include_name_and_path_lines=$(for hc in $components; do
  for hf in "$root/$hc"/*.h; do
    [ -f "$hf" ] && echo "${hf##*/} $hc/${hf##*/}"
  done
  for hf in "$root/$hc"/test/*.h; do
    [ -f "$hf" ] && echo "test/${hf##*/} $hc/test/${hf##*/}"
  done
done)
paths_of_header_named() { echo "$include_name_and_path_lines" | awk -v n="$1" '$1 == n { print $2 }'; }
names=$(echo "$include_name_and_path_lines" | awk 'NF == 2 { print $1 }' | LC_ALL=C sort)
for dn in $(echo "$names" | uniq -d); do
  echo "layering: two headers named $dn:" $(paths_of_header_named "$dn"); bad=1
done
for un in $(echo "$names" | uniq); do
  theirs=
  case $un in
    test/*) [ -f "../libft/$un" ] && theirs="libft's $un" ;;
    *)
      ul=$(libft_component_holding_header "$un")
      [ "$ul" != none ] && theirs="libft's $ul/$un"
      [ -f "../ftio/$un" ] && theirs="ftio's $un" ;;
  esac
  if [ -n "$theirs" ]; then
    echo "layering:" $(paths_of_header_named "$un") "has the name of $theirs"; bad=1
  fi
done
for c in $components; do
  for f in "$root/$c"/*.[ch] "$root/$c"/test/*.[ch]; do
    [ -f "$f" ] || continue
    name=${f#"$root"/}
    for h in $(included_header_names "$f"); do
      case $h in
        test/*) continue ;;
        */*)
          case $h in
            *..*) ;;
            *) names_sancho_libft_or_ftio_file "$h" || continue ;;
          esac
          echo "layering: $name includes $h (by path)"; bad=1; continue ;;
      esac
      [ "$h" = "$header_made_by_each_build" ] && continue
      hc=$(component_holding_header "$h")
      if [ "$hc" != none ]; then
        case " $(components_includable_by $c) " in
          *" $hc "*) ;;
          *)
            if [ $c != pico ] || [ "$hc/$h" != "$server_header_pico_may_include" ]; then
              echo "layering: $name includes $hc/$h ($c: $(components_includable_by $c) only)"; bad=1
            fi ;;
        esac
        continue
      fi
      hl=$(libft_component_holding_header "$h")
      if [ "$hl" != none ]; then
        case $hl in
          core) ;;
          science)
            if runs_on_pico_unchanged $c; then
              echo "layering: $name includes $hl/$h ($c: libft's core only)"
              bad=1
            fi ;;
          *) echo "layering: $name includes $hl/$h (libft's core and science only)"; bad=1 ;;
        esac
        continue
      fi
      if [ -f "../ftio/$h" ] && [ "$h" != io_scsi.h ] && runs_on_pico_unchanged $c; then
        echo "layering: $name includes $h ($c: of ftio, io_scsi.h only)"; bad=1
      fi
    done
  done
done
[ $bad = 0 ] && echo "layering: ok"
exit $bad
