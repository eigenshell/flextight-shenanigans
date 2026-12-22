#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

MAKEFILE=sancho/posix/Makefile
NAME=PICO_STATIC_RAM_BUDGET_BYTES
HEAP_LIMITS=sancho/pico/ram_limits.ld
FIX="the Pico's RAM budget never rises: free static RAM instead (smaller tables, strings built when used, buffers shared)"

heap_min_in() {
  sed -nE 's/^PICO_HEAP_MIN_BYTES = ([0-9]+);$/\1/p' | head -1
}

budget_in() {
  sed -nE "s/^$NAME[[:space:]]*=[[:space:]]*([0-9]+)[[:space:]]*$/\1/p" | head -1
}

refuse() {
  echo "::error file=$MAKEFILE::$1; $FIX" >&2
  exit 1
}

check() {
  base_ref=$1
  head_budget=$(budget_in <"$MAKEFILE")
  [ -n "$head_budget" ] || refuse "$MAKEFILE no longer sets $NAME = <bytes>"
  grep -qF -- "--budget \$($NAME)" "$MAKEFILE" || refuse "$MAKEFILE's ram-budget rule no longer passes --budget \$($NAME)"
  grep -qF ".forgejo/ram-ceiling.sh check" .forgejo/workflows/ci.yml || refuse "ci.yml no longer runs .forgejo/ram-ceiling.sh check"
  base_budget=$(git show "$base_ref:$MAKEFILE" | budget_in)
  [ -n "$base_budget" ] || refuse "$base_ref has no $NAME to compare with"
  [ "$head_budget" -le "$base_budget" ] || refuse "$NAME rose from $base_budget to $head_budget"
  echo "ram-ceiling: $NAME $head_budget, at most $base_budget on $base_ref"
  head_heap=$(heap_min_in <"$HEAP_LIMITS")
  [ -n "$head_heap" ] || refuse "$HEAP_LIMITS no longer sets PICO_HEAP_MIN_BYTES"
  grep -qF /ram_limits.ld sancho/pico/CMakeLists.txt || refuse "the Pico no longer links $HEAP_LIMITS"
  base_heap=$(git show "$base_ref:$HEAP_LIMITS" 2>/dev/null | heap_min_in)
  [ "$head_heap" -ge "${base_heap:-0}" ] || refuse "PICO_HEAP_MIN_BYTES fell from $base_heap to $head_heap"
}

hook() {
  hook_input=$(cat)
  tool=$(jq -r '.tool_name // empty' <<<"$hook_input")
  if [ "$tool" = Bash ]; then
    command_text=$(jq -r '.tool_input.command // empty' <<<"$hook_input")
    if grep -qE "$NAME|sancho/posix/Makefile|posix/Makefile|\bMakefile\b.*posix" <<<"$command_text" &&
      grep -qE '\b(sed|perl)\b[^|;&]* -[a-z]*i|(^|[^0-9&])>|\btee\b|python|\bawk\b|\bed\b|\bmv\b|\bcp\b' <<<"$command_text"; then
      echo "refused: a shell command that may write $NAME or $MAKEFILE; edit $MAKEFILE with the Edit tool instead. $FIX" >&2
      exit 1
    fi
    exit 0
  fi
  new_text=$(jq -r '.tool_input | [.content, .new_string, (.edits // [] | .[].new_string)] | map(select(. != null)) | join("\n")' <<<"$hook_input")
  new_budget=$(budget_in <<<"$new_text")
  [ -n "$new_budget" ] || exit 0
  file=$(jq -r '.tool_input.file_path // empty' <<<"$hook_input")
  old_budget=$(budget_in <"$file" 2>/dev/null || true)
  if [ -z "$old_budget" ] || [ "$new_budget" -gt "$old_budget" ]; then
    echo "refused: $NAME ${old_budget:-unset} -> $new_budget; $FIX" >&2
    exit 1
  fi
  exit 0
}

case "${1:-}" in
  check) check "${2:-origin/main}" ;;
  hook) hook ;;
  *)
    echo "usage: $0 check [BASE_REF] | hook" >&2
    exit 2
    ;;
esac
