#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

SUBJECT_MAX_CHARS=72
LINE_MAX_CHARS=72
BODY_MAX_LINES=8
BODY_MAX_CHARS=600

what=$1
text=$(cat | tr -d '\r')
subject=$(printf '%s\n' "$text" | head -1)
body=$(printf '%s\n' "$text" | tail -n +2 | sed '/./,$!d')
bad=0

refuse() {
  echo "$what: $1" >&2
  bad=1
}

[ -n "$subject" ] || refuse "no subject line"
[ "${#subject}" -le "$SUBJECT_MAX_CHARS" ] ||
  refuse "subject is ${#subject} chars, at most $SUBJECT_MAX_CHARS: say what changed, not how"
lines=$(printf '%s' "$body" | grep -c . || true)
[ "$lines" -le "$BODY_MAX_LINES" ] ||
  refuse "body is $lines lines, at most $BODY_MAX_LINES: keep what a reviewer needs, drop the rest"
[ "${#body}" -le "$BODY_MAX_CHARS" ] ||
  refuse "body is ${#body} chars, at most $BODY_MAX_CHARS: keep what a reviewer needs, drop the rest"
long=$(printf '%s\n' "$body" | awk -v max="$LINE_MAX_CHARS" 'length > max' | head -1)
[ -z "$long" ] || refuse "a body line is over $LINE_MAX_CHARS chars: wrap it"
exit "$bad"
