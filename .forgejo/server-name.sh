#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

NICKNAME='(?<![A-Za-z])([F]|f)orges?(?![a-z])|(?<=[a-z])[F]orges?(?![a-z])|(?<![A-Za-z])[F]ORGES?(?![A-Za-z])'
ADVICE="the Git server by a nickname: say Forgejo (or GitHub, for the mirror)"
NO_COMMIT='^0+$'
bad=0

usage() {
  echo "usage: server-name.sh tree [commit] | text <what> (on stdin) | push (git's pre-push lines on stdin)" >&2
  exit 2
}

refuse_the_hits_of() {
  local what=$1 hits status=0
  shift
  hits=$("$@") || status=$?
  if [ "$status" -gt 1 ]; then
    echo "server-name.sh: could not search $what" >&2
    exit 2
  fi
  [ -n "$hits" ] || return 0
  printf '%s\n' "$hits" >&2
  echo "$what names $ADVICE" >&2
  bad=1
}

check_text() {
  refuse_the_hits_of "$1" grep -nP "$NICKNAME"
}

check_tree() {
  refuse_the_hits_of "a file" git grep -nIP "$NICKNAME" "$1" --
  git ls-tree -r --name-only "$1" >/dev/null
  check_text "a path" < <(git ls-tree -r --name-only "$1")
}

branch_behind() {
  if [ "$1" = HEAD ]; then git symbolic-ref -q --short HEAD || true; else echo "$1"; fi
}

check_push() {
  local local_ref commit remote_ref remote_commit unpushed
  while read -r local_ref commit remote_ref remote_commit; do
    if [[ "$commit" =~ $NO_COMMIT ]]; then continue; fi
    check_text "a branch" < <(branch_behind "$local_ref"; echo "$remote_ref")
    check_tree "$commit"
    for unpushed in $(git rev-list --no-merges "$commit" --not --remotes); do
      check_text "commit message ${unpushed:0:9}" < <(git log -1 --format=%B "$unpushed")
    done
  done
}

case "${1:-}" in
  tree) check_tree "${2:-HEAD}" ;;
  text) check_text "${2:?}" ;;
  push) check_push ;;
  *) usage ;;
esac
exit "$bad"
