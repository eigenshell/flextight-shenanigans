#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
NOT_AGAIN="was green before on this branch: not run again"

usage() {
  echo "usage: tools/green.sh ledger | has <name> | record <name> | once <command...>" >&2
  echo "       tools/green.sh went-red <job> <commit>" >&2
  echo "  What was green once on a branch never runs there again, whatever is committed after it." >&2
  echo "  Only a job that goes red on Forgejo runs again, once per red commit (tools/pr.sh watch)" >&2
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

is_a_local_job() {
  case "$1" in
    format | hygiene | lint | page | model | browser | pico | gpu) ;;
    sanitize | sanitize-engine | pytest | pytest-qx | pytest-engine) ;;
    *) return 1 ;;
  esac
}

is_of_job() {
  local test=${2#* } folder=${2#make *:}
  case "$1/$2" in
    "$1/every job" | "$1/job $1" | "$1/job $1 "*) ;;
    */"pytest "*) [[ "$job_in_its_workflow" == *"${test%%::*}"* ]] ;;
    sanitize*/"make sanitized:"* | sanitize*/"make "*_sanitized*)
      [[ "$job_in_its_workflow" == *"make -C ${folder%% *} "* ]]
      ;;
    "browser/make plain:sancho/browser "*) ;;
    "page/make plain:tools/page "*) ;;
    "model/make plain:tests/tla "*) ;;
    *) return 1 ;;
  esac
}

workflow_part_of() {
  local workflows="$ROOT/.forgejo/workflows"
  if [ "$1" = gpu ]; then
    cat "$workflows/gpu.yml"
  else
    sed -n "/^  $1:\$/,/^  [a-z-]*:\$/p" "$workflows/ci.yml"
  fi
}

went_red() {
  local job=$1 commit=$2 name still_green="" job_in_its_workflow
  [ -n "$ledger" ] && is_a_local_job "$job" || return 0
  ! has "red $job $commit" || return 0
  job_in_its_workflow=$(workflow_part_of "$job")
  while IFS= read -r name; do
    is_of_job "$job" "$name" || still_green+="$name"$'\n'
  done <"$ledger"
  printf '%s' "$still_green" >"$ledger"
  record "red $job $commit"
  echo "$job went red on ${commit:0:9}: tools/ci-local.sh runs it again, and nothing else"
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
  went-red/2) went_red "$1" "$2" ;;
  *) usage ;;
esac
