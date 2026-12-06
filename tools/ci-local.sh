#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

JOBS_CHEAPEST_FIRST="format hygiene lint model sanitize pytest browser page pico"
CONTAINER_CAP="--memory=4g --memory-swap=4g --cpus=4"
RUNNER=$(command -v forgejo-runner || echo "$HOME/.local/bin/forgejo-runner")

die() {
  echo "ci-local.sh: $*" >&2
  exit 1
}

usage() {
  echo "usage: tools/ci-local.sh [job...]" >&2
  echo "  runs ci.yml's pull_request jobs on HEAD's commit in Docker, one at a time;" >&2
  echo "  all green stamps HEAD's tree, which tools/pr.sh draft requires" >&2
  exit 2
}

case "${1:-}" in -h | --help) usage ;; esac

[ -x "$RUNNER" ] || die "no forgejo-runner: install v13.2.0 into ~/.local/bin"
docker info >/dev/null 2>&1 || die "Docker refuses this user: log in again after joining \
the docker group, or run it as: echo tools/ci-local.sh | newgrp docker"
git diff --quiet HEAD || die "uncommitted changes: commit them, CI checks HEAD's commit"

repo=$(git rev-parse --show-toplevel)
stamps="$(git rev-parse --path-format=absolute --git-common-dir)/ci-local-green"
sha=$(git rev-parse HEAD)
tree=$(git rev-parse "HEAD^{tree}")
jobs=${*:-$JOBS_CHEAPEST_FIRST}

work=$(mktemp -d -t ci-local.XXXXXX)
failure_logs=${TMPDIR:-/tmp}
trap 'rm -rf "$work"' EXIT
git clone -q "$repo" "$work/repo"
git -C "$work/repo" fetch -q "$repo" "+refs/remotes/origin/main:refs/remotes/origin/main"
git -C "$work/repo" -c advice.detachedHead=false checkout -q --detach "$sha"

for job in $jobs; do
  echo "== $job"
  start=$SECONDS
  nice "$RUNNER" exec -C "$work/repo" -W .forgejo/workflows/ci.yml \
    -E pull_request -j "$job" --container-opts "$CONTAINER_CAP" >"$work/$job.log" 2>&1 || {
    tail -60 "$work/$job.log"
    cp "$work/$job.log" "$failure_logs/ci-local-$job.log"
    die "$job failed on ${sha:0:9}; whole log $failure_logs/ci-local-$job.log"
  }
  echo "   green in $((SECONDS - start)) s"
done

if [ -z "${*:-}" ]; then
  echo "$tree" >>"$stamps"
  echo "all green on ${sha:0:9}: tools/pr.sh draft may push it"
fi
