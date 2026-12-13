#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
shopt -s nocasematch

MAX_FILE_KB=512
bad=0

fail() {
  echo "::error file=$1::$1: $2"
  bad=1
}

OWN_TRAINED_MODELS_PUBLISHED_ON_PURPOSE="quixote/www/dust.bin quixote/www/orient.bin"
is_own_trained_model() {
  case " $OWN_TRAINED_MODELS_PUBLISHED_ON_PURPOSE " in
    *" $1 "*) return 0 ;;
  esac
  return 1
}

most_bytes_of() {
  case "$1" in
    quixote/www/orient.bin) echo 140000 ;;
    *) echo $((MAX_FILE_KB * 1024)) ;;
  esac
}

reason_path_may_not_be_public() {
  case "$1" in
    docs/agents/*.md | docs/adr/*.md | docs/webgpu.md) ;;
    notes/* | docs/* | traces/* | extracted/* | styles/* | fc403_eng/* | \
      fc4891win/* | flexcolor-*/* | tools/ghidra_*/* | tools/*-src/* | \
      tools/unshield-build/*)
      echo "private or vendor directory" ;;
    *MICROCOD.* | *.dll | *.exe | *.cab | *.pkg | *.icc | *.icm)
      echo "vendor binary, firmware or profile" ;;
    *.fff | *.3fr | *.raw | *.raw.* | *.dng | *.tif | *.tiff | *.jpg | \
      *.jpeg | *.png)
      echo "scan or image" ;;
    *.jsonl | *.bin | *.pdf)
      echo "trace, dump or document" ;;
  esac
}

paths_in_head_and_added_in_range() {
  git ls-files
  if [ $# -gt 0 ]; then
    git log --format= --name-only --diff-filter=AR "$1"
  fi
}

while IFS= read -r path; do
  [ -n "$path" ] || continue
  if is_own_trained_model "$path"; then continue; fi
  why=$(reason_path_may_not_be_public "$path")
  if [ -n "$why" ]; then fail "$path" "$why"; fi
done < <(paths_in_head_and_added_in_range "$@" | sort -u)

while IFS=$'\t' read -r eol path; do
  if is_own_trained_model "$path"; then continue; fi
  case "$eol" in
    i/-text*) fail "$path" "binary file" ;;
  esac
done < <(git ls-files --eol | sed -E 's/^([^ ]+) .*\t/\1\t/')

while IFS=$'\t' read -r meta path; do
  bytes=${meta##* }
  most_bytes=$(most_bytes_of "$path")
  if [ "$bytes" -gt "$most_bytes" ]; then
    fail "$path" "$bytes bytes, over $most_bytes"
  fi
done < <(git ls-tree -r -l HEAD)

is_markdown_people_read() {
  case "$1" in
    README.md | */README.md | FEATURES.md | STYLEGUIDE.md)
      return 0 ;;
    GLOSSARY.md | docs/agents/*.md | docs/adr/*.md | docs/webgpu.md)
      return 0 ;;
  esac
  return 1
}

while IFS= read -r markdown; do
  if ! is_markdown_people_read "$markdown"; then
    fail "$markdown" "markdown outside READMEs, FEATURES, STYLEGUIDE, GLOSSARY, docs/agents and docs/adr; a rule becomes a check, a plan goes in notes/"
  fi
done < <(git ls-files '*.md')

calibration_sliced_at_a_fixed_line='\b[A-Za-z_]*cal[A-Za-z_]*[[:space:]]*\[[[:space:]]*(-?[0-9]+[[:space:]]*:[[:space:]]*-?[0-9]*|-?[0-9]*[[:space:]]*:[[:space:]]*-?[0-9]+)[[:space:]]*\]'
while IFS= read -r script; do
  if grep -qE "$calibration_sliced_at_a_fixed_line" "$script"; then
    fail "$script" "calibration data sliced at a fixed line: the dark/white switch moves with the line period; classify lines by level (libft ft_split_cal)"
  fi
done < <(git ls-files '*.py')

SANCHO_ACCESS_POINT_SUBNET='192\.168\.4\.[0-9]{1,3}'
octet='(25[0-5]|2[0-4][0-9]|1?[0-9]?[0-9])'
private_or_tailnet_ip="(^|[^0-9.])(10(\\.$octet){3}|(192\\.168|172\\.(1[6-9]|2[0-9]|3[01])|100\\.(6[4-9]|[7-9][0-9]|1[01][0-9]|12[0-7]))(\\.$octet){2})($|[^0-9.])"
tailnet_host='\b[a-z0-9-]+\.ts\.net\b'
home_directory='/(home|Users)/[A-Za-z0-9_]'
while IFS= read -r hit; do
  path=${hit%%:*}
  rest=${hit#*:}
  fail "$path" "private address or home path on line ${rest%%:*}: read it from config or the environment like tools/pr.sh does with ~/.config/forgejo/url; tests use 192.0.2.x, 198.51.100.x or 203.0.113.x"
done < <(git grep -nIE "$private_or_tailnet_ip|$tailnet_host|$home_directory" |
  grep -vE "^[^:]+:[0-9]+:.*$SANCHO_ACCESS_POINT_SUBNET" || true)

make_rule_line='^[^[:space:]#=:][^=:]*:([^=:]|$)'
while IFS= read -r sources_list; do
  if grep -qE "$make_rule_line" "$sources_list"; then
    fail "$sources_list" "a rule in a sources.mk, which holds variables only"
  fi
done < <(git ls-files '*sources.mk')

while IFS= read -r makefile; do
  if grep -qE '^include .*sources\.mk' "$makefile" &&
    ! grep -qE '^\.DEFAULT_GOAL :?=' "$makefile"; then
    fail "$makefile" "includes a sources.mk but sets no .DEFAULT_GOAL"
  fi
done < <(git ls-files '*Makefile')

if [ $# -gt 0 ]; then
  for commit in $(git rev-list --no-merges "$1"); do
    if ! git log -1 --format=%B "$commit" | .forgejo/attribution.sh; then
      fail "$commit" "commit message carries a tool attribution line"
    fi
  done
fi

if [ "$bad" -ne 0 ]; then
  echo "hygiene: see the errors above; such files belong in ignored notes/"
  exit 1
fi
echo "hygiene: ok"
