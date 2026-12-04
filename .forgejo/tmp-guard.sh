#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

SCRATCH_ROOT=/tmp/claude-scratch

hook_input=$(cat)
session_id=$(jq -r '.session_id // empty' <<<"$hook_input")
scratch="$SCRATCH_ROOT/$session_id"
text_naming_paths=$(jq -r '.tool_input | [.command, .file_path, .path, .notebook_path, .pattern] | map(select(. != null)) | join("\n")' <<<"$hook_input")

foreign_tmp_paths=$(grep -oE '(^|[^A-Za-z0-9_./~-])/tmp(/[^][:space:]"'"'"'`;|&<>(){}]*)?' <<<"$text_naming_paths" |
  sed -E 's#^[^/]##' |
  while read -r tmp_path; do
    [ -n "$session_id" ] && { [ "$tmp_path" = "$scratch" ] || [[ "$tmp_path" == "$scratch/"* ]]; } && continue
    [ -n "$session_id" ] && [[ "$tmp_path" =~ ^/tmp/claude-[0-9]+/[^/]+/$session_id(/|$) ]] && continue
    echo "$tmp_path"
  done || true)

if [ -n "$foreign_tmp_paths" ]; then
  echo "refused: $(head -1 <<<"$foreign_tmp_paths") is in /tmp, which every session shares and which outlives them, so a later session reads it as current." >&2
  echo "Use \$CLAUDE_SCRATCH ($scratch, also \$TMPDIR): it is deleted when this session ends. A tool worth keeping goes in tools/; a log is never kept." >&2
  exit 1
fi
