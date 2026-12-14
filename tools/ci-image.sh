#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

NAME=ft-ci
DOCKERFILE=.forgejo/ci-image/Dockerfile
INPUTS="$DOCKERFILE tools/site/deps.sh .forgejo/ci-image/ft-checkout"
RUNNER_HOST_FILE="$HOME/.config/forgejo/runner-host"
DEFAULT_RUNNER_HOST=git
TAGS_KEPT=3

die() {
  echo "ci-image.sh: $*" >&2
  exit 1
}

usage() {
  echo "usage: tools/ci-image.sh tag|check|local|runner" >&2
  echo "  tag     the image every workflow runs in, named by its inputs' hash" >&2
  echo "  check   fail when a workflow names another image" >&2
  echo "  local   build it into this machine's Docker, unless it is there" >&2
  echo "  runner  build it into the CI runner's Docker over ssh, unless it is there" >&2
  exit 2
}

cd "$(git rev-parse --show-toplevel)"

tag() {
  echo "$NAME:$(cat $INPUTS | sha256sum | cut -c1-12)"
}

check() {
  local want stale
  want=$(tag)
  stale=$(grep -Hn '^ *image:' .forgejo/workflows/*.yml | grep -v "image: $want\$" || true)
  [ -z "$stale" ] || die "every workflow runs in $want, not:
$stale"
}

build_into() {
  local want in_use old
  want=$(tag)
  if ! "$@" image inspect "$want" >/dev/null 2>&1; then
    echo "building $want; once per change to: $INPUTS"
    tar -c $INPUTS | "$@" build -q -t "$want" -f "$DOCKERFILE" - >/dev/null
  fi
  in_use=$("$@" ps -a --format '{{.Image}}')
  "$@" images "$NAME" --format '{{.Repository}}:{{.Tag}}' | tail -n +$((TAGS_KEPT + 1)) |
    while read -r old; do
      [ "$old" = "$want" ] || grep -qxF "$old" <<<"$in_use" || "$@" rmi "$old" >/dev/null
    done
}

case "${1:-}" in
  tag) tag ;;
  check) check ;;
  local) build_into docker ;;
  runner)
    host=$(cat "$RUNNER_HOST_FILE" 2>/dev/null || echo "$DEFAULT_RUNNER_HOST")
    build_into docker -H "ssh://$host"
    ;;
  *) usage ;;
esac
