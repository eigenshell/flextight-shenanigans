#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
root=${1:-.}
components="core posix api setup update app pico browser"
libft_dirs="core codec science plan"
header_made_by_each_build=sc_version.h
headers_of_scan_behaviour="sc_queue.h sc_scan.h sc_window.h"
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
    api | setup | update) echo "$1 core" ;;
    app) echo "app core api setup update" ;;
    posix | pico | browser) echo "$1 core api setup update app" ;;
  esac
}
is_platform() { case $1 in posix | pico | browser) return 0 ;; *) return 1 ;; esac; }
may_include_libft_science() { case $1 in app | posix | pico) return 0 ;; *) return 1 ;; esac; }
may_include_ftio_beyond_io_scsi() { case $1 in posix | pico | browser) return 0 ;; *) return 1 ;; esac; }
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
is_one_code_for_every_platform() { [ "$1" = app ]; }
conditional_lines_beyond_the_include_guard() {
  awk -v is_header="$2" '
    FNR == line_after_the_first_conditional { define_after_it = $0 }
    /^[[:space:]]*#[[:space:]]*(if|ifdef|ifndef|elif|else|endif)([^[:alnum:]_]|$)/ {
      count++; line[count] = FNR; text[count] = $0
      if (count == 1) line_after_the_first_conditional = FNR + 1
    }
    END {
      first = 1; last = count
      guard = text[1]; sub(/^#ifndef /, "", guard)
      if (is_header == "yes" && count >= 2 && text[1] ~ /^#ifndef [A-Z0-9_]+_H$/ &&
          define_after_it == "#define " guard && text[count] ~ /^#endif/) {
        first = 2; last = count - 1
      }
      for (i = first; i <= last; i++) print line[i]
    }' "$1"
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
      Makefile | sources.mk | mbedtls.mk | README.md) ;;
      libsancho.a | scanner.syms | *.o | *.d) ;;
      *) echo "layering: $top sits at the top (Makefile, sources.mk, mbedtls.mk, README.md)"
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
    if is_one_code_for_every_platform $c; then
      case $f in *.h) is_header=yes ;; *) is_header=no ;; esac
      for at in $(conditional_lines_beyond_the_include_guard "$f" $is_header); do
        echo "layering: $name:$at has a preprocessor conditional: $c/ is one code for every platform (a platform difference goes through sc_platform or the config; only a header's include guard may be an #ifndef)"
        bad=1
      done
    fi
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
      if is_platform $c; then
        case " $headers_of_scan_behaviour " in
          *" $h "*)
            echo "layering: $name includes $h: scan behaviour lives in app/"
            bad=1; continue ;;
        esac
      fi
      hc=$(component_holding_header "$h")
      if [ "$hc" != none ]; then
        case " $(components_includable_by $c) " in
          *" $hc "*) ;;
          *)
            echo "layering: $name includes $hc/$h ($c: $(components_includable_by $c) only)"; bad=1 ;;
        esac
        continue
      fi
      hl=$(libft_component_holding_header "$h")
      if [ "$hl" != none ]; then
        case $hl in
          core) ;;
          science)
            if ! may_include_libft_science $c; then
              echo "layering: $name includes $hl/$h ($c: libft's core only)"
              bad=1
            fi ;;
          *) echo "layering: $name includes $hl/$h (libft's core and science only)"; bad=1 ;;
        esac
        continue
      fi
      if [ -f "../ftio/$h" ] && [ "$h" != io_scsi.h ] && ! may_include_ftio_beyond_io_scsi $c; then
        echo "layering: $name includes $h ($c: of ftio, io_scsi.h only)"; bad=1
      fi
    done
  done
done
[ $bad = 0 ] && echo "layering: ok"
exit $bad
