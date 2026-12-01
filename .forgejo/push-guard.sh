#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

command_text=$(cat)
if echo "$command_text" | grep -qE '\bgit( -C [^ ]+)? push\b' &&
  echo "$command_text" | grep -qE 'refs/for/|\bmain\b'; then
  echo "PRs go through tools/pr.sh: draft (one squashed commit), watch, then ready once CI is green" >&2
  exit 1
fi
