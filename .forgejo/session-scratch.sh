#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

SCRATCH_ROOT=/tmp/claude-scratch

session_id=$(jq -r '.session_id // empty')
[[ "$session_id" =~ ^[A-Za-z0-9_-]+$ ]] || exit 0
scratch="$SCRATCH_ROOT/$session_id"

case "${1:-}" in
  start)
    mkdir -p "$scratch"
    if [ -n "${CLAUDE_ENV_FILE:-}" ]; then
      printf 'export CLAUDE_SCRATCH=%q\nexport TMPDIR=%q\n' "$scratch" "$scratch" >>"$CLAUDE_ENV_FILE"
    fi
    echo "scratch for this session: $scratch (\$CLAUDE_SCRATCH, also \$TMPDIR); deleted when the session ends"
    ;;
  end)
    rm -rf -- "$scratch"
    git -C "${CLAUDE_PROJECT_DIR:-.}" worktree prune 2>/dev/null || true
    ;;
  *)
    echo "usage: session-scratch.sh start|end (hook JSON on stdin)" >&2
    exit 2
    ;;
esac
