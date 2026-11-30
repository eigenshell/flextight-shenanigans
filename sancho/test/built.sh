#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Every source is built, and as what its folder says: each .c in a
# component's folder or its test/ sits in that component's build lists,
# each file listed is there, and each test listed is run by make test.
# A file no list names would never be compiled nor checked; one listed
# as another component's would be checked by that one's rules (contract).
# The lists, by component (paths from sancho/):
#   core, posix, api        CORE, POSIX, API and their tests (Makefile)
#   setup, update           their units (sources.mk) and tests (Makefile)
#   server                  server/Makefile's own (make -C server units)
#   pico                    the bare names in pico/CMakeLists.txt's
#                           *_SOURCES lists (pico/test/ has its own)
# and what make test runs (its ./ words, make -n): sancho's and the
# server's.
# Usage: sh test/built.sh root core: file... posix: file... ... run: test...
# (from sancho/; a word ending in : starts the next list; root holds the
# files checked, test/bad_tree is the check's own negative sample)
root=$1
shift
components="core posix api setup update server pico"
# the lists read: one "component path" line per file listed, and the
# tests run one per line
group=
listed=
run=
for word; do
  case $word in
    *:) group=${word%:} ;;
    *)
      if [ "$group" = run ]; then
        run="$run
$word"
      else
        listed="$listed
$group $word"
      fi ;;
  esac
done
bad=0
# each file listed: in its component's folder, there, and run if a test
while read -r lc lf; do
  [ -n "$lc" ] || continue
  case $lf in
    "$lc"/*) ;;
    *) echo "built: $lc lists $lf, which sits in ${lf%%/*}/"; bad=1 ;;
  esac
  if [ ! -f "$root/$lf" ]; then
    echo "built: $lf is listed but missing"; bad=1
  fi
  case $lf in
    */test/test_*.c)
      if ! echo "$run" | grep -Fxq "${lf%.c}"; then
        echo "built: ${lf%.c} is listed but make test never runs it"; bad=1
      fi ;;
  esac
done <<EOF
$listed
EOF
# each file of a folder: in that component's lists
for c in $components; do
  tests="$root/$c/test/*.c"
  [ $c = pico ] && tests=
  for f in "$root/$c"/*.c $tests; do
    [ -f "$f" ] || continue
    name=${f#"$root"/}
    if ! echo "$listed" | grep -Fxq "$c $name"; then
      echo "built: $name is in none of $c's build lists"; bad=1
    fi
  done
done
[ $bad = 0 ] && echo "built: ok (each source in its component's build)"
exit $bad
