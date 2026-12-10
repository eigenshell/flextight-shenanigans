#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
root=$1
shift
components="core posix api setup app pico browser windows simulated emulated"
group=
listed_component_paths=
tests_run=
for word; do
  case $word in
    *:) group=${word%:} ;;
    *)
      if [ "$group" = run ]; then
        tests_run="$tests_run
$word"
      else
        listed_component_paths="$listed_component_paths
$group $word"
      fi ;;
  esac
done
bad=0
while read -r listed_component listed_file; do
  [ -n "$listed_component" ] || continue
  case $listed_file in
    "$listed_component"/*) ;;
    *) echo "built: $listed_component lists $listed_file, which sits in ${listed_file%%/*}/"; bad=1 ;;
  esac
  if [ ! -f "$root/$listed_file" ]; then
    echo "built: $listed_file is listed but missing"; bad=1
  fi
  case $listed_file in
    */test/test_*.c)
      if ! echo "$tests_run" | grep -Fxq "${listed_file%.c}"; then
        echo "built: ${listed_file%.c} is listed but make test never runs it"; bad=1
      fi ;;
  esac
done <<EOF
$listed_component_paths
EOF
for c in $components; do
  tests="$root/$c/test/*.c"
  [ $c = pico ] && tests=
  for f in "$root/$c"/*.c $tests; do
    [ -f "$f" ] || continue
    name=${f#"$root"/}
    if ! echo "$listed_component_paths" | grep -Fxq "$c $name"; then
      echo "built: $name is in none of $c's build lists"; bad=1
    fi
  done
done
[ $bad = 0 ] && echo "built: ok (each source in its component's build)"
exit $bad
