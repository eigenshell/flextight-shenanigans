#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
NOT_AGAIN="was green before on this branch: not run again"

usage() {
  echo "usage: tools/green.sh ledger | has <name> | record <name> | went-red <job> | once <command...>" >&2
  echo "  What was green once on a branch never runs there again, whatever is committed after it," >&2
  echo "  but a job that went red on Forgejo (tools/pr.sh watch)." >&2
  echo "  FT_GREEN_PROGRAMS, a file in a tree that stays built, also skips on every branch a test" >&2
  echo "  program whose bytes, arguments, settings and data files are those of a green run." >&2
  exit 2
}

branch_or_detached_worktree() {
  git symbolic-ref -q --short HEAD ||
    echo "detached/$(basename "$(git rev-parse --show-toplevel)")"
}

find_ledger() {
  if [ -n "${FT_GREEN_LEDGER:-}" ]; then
    echo "$FT_GREEN_LEDGER"
    return
  fi
  [ -z "${CI:-}" ] || return 0
  git rev-parse --git-dir >/dev/null 2>&1 || return 0
  local branch ledgers
  branch=$(branch_or_detached_worktree)
  [ "$branch" != main ] || return 0
  ledgers="$(git rev-parse --path-format=absolute --git-common-dir)/green-once"
  mkdir -p "$ledgers"
  touch "$ledgers/${branch//\//%}"
  echo "$ledgers/${branch//\//%}"
}

has() {
  [ -n "$ledger" ] && grep -qxF -- "$1" "$ledger"
}

record() {
  [ -z "$ledger" ] || has "$1" || printf '%s\n' "$1" >>"$ledger"
}

went_red() {
  has "job $1" || return 0
  local other_jobs
  other_jobs=$(grep '^job ' "$ledger" | grep -vxF "job $1" || true)
  printf '%s\n' "$other_jobs" >"$ledger"
}

fingerprint_of_all_it_reads() {
  {
    pwd
    printf '%s\n' "$@" "${FT_TEST_CFLAGS:-}"
    env | grep -E '^(FTIO|FTWEBD|QX|SC)_' | LC_ALL=C sort
    cat -- "$1"
    git ls-tree -r --full-tree HEAD -- holders libft quixote sancho |
      grep -vE '\.(c|h|js|mjs|css|html|md|py)$'
  } | sha256sum
}

run_once() {
  local build=plain name same_program=""
  if [ -n "${FT_GREEN_PROGRAMS:-}" ] && [[ "$1" == ./* ]]; then
    same_program=$(fingerprint_of_all_it_reads "$@")
    if grep -qxF "$same_program" "$FT_GREEN_PROGRAMS" 2>/dev/null; then
      echo "$* is the same program with the same input that was green before: not run again"
      return
    fi
  fi
  case "${FT_TEST_CFLAGS:-}" in *-fsanitize*) build=sanitized ;; esac
  name="make $build:${PWD#"$ROOT"/} $*"
  if has "$name"; then
    echo "$* $NOT_AGAIN"
    return
  fi
  "$@" || exit $?
  record "$name"
  [ -z "$same_program" ] || echo "$same_program" >>"$FT_GREEN_PROGRAMS"
}

[ $# -gt 0 ] || usage
action=$1
shift
ledger=$(find_ledger)
case "$action/$#" in
  ledger/0) echo "$ledger" ;;
  has/1) has "$1" ;;
  record/1) record "$1" ;;
  went-red/1) went_red "$1" ;;
  once/0) usage ;;
  once/*) run_once "$@" ;;
  *) usage ;;
esac
