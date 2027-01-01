#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
NOT_AGAIN="was green before on this branch: not run again"

usage() {
  echo "usage: tools/green.sh ledger | has <name> | record <name> | once <command...>" >&2
  echo "  What was green once on a branch never runs there again, whatever is committed after it." >&2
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

run_once() {
  local build=plain name
  case "${FT_TEST_CFLAGS:-}" in *-fsanitize*) build=sanitized ;; esac
  name="make $build:${PWD#"$ROOT"/} $*"
  if has "$name"; then
    echo "$* $NOT_AGAIN"
    return
  fi
  "$@" || exit $?
  record "$name"
}

[ $# -gt 0 ] || usage
action=$1
shift
ledger=$(find_ledger)
case "$action/$#" in
  ledger/0) echo "$ledger" ;;
  has/1) has "$1" ;;
  record/1) record "$1" ;;
  once/0) usage ;;
  once/*) run_once "$@" ;;
  *) usage ;;
esac
