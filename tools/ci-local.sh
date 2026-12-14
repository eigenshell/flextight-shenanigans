#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

JOBS_LONGEST_FIRST="sanitize pytest pico page browser model format hygiene lint"
JOBS_AT_ONCE=${CI_LOCAL_JOBS_AT_ONCE:-3}
SLOTS_SHARED_BY_EVERY_CHECKOUT=${XDG_RUNTIME_DIR:-$HOME/.cache}/ci-local-slots
CONTAINER_CAP_AS_ON_THE_RUNNER="--memory=4g --memory-swap=4g --cpus=2"
RUNNER=$(command -v forgejo-runner || echo "$HOME/.local/bin/forgejo-runner")

die() {
  echo "ci-local.sh: $*" >&2
  exit 1
}

usage() {
  echo "usage: tools/ci-local.sh [job...]" >&2
  echo "  runs ci.yml's pull_request jobs on HEAD's commit in Docker, $JOBS_AT_ONCE at once on this machine" >&2
  echo "  (CI_LOCAL_JOBS_AT_ONCE); all green stamps HEAD's tree, which tools/pr.sh draft requires" >&2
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
jobs=${*:-$JOBS_LONGEST_FIRST}

work=$(mktemp -d -t ci-local.XXXXXX)
failure_logs=${TMPDIR:-/tmp}
trap 'rm -rf "$work"' EXIT
git clone -q "$repo" "$work/repo"
git -C "$work/repo" fetch -q "$repo" "+refs/remotes/origin/main:refs/remotes/origin/main"
git -C "$work/repo" -c advice.detachedHead=false checkout -q --detach "$sha"
(cd "$work/repo" && tools/ci-image.sh local)

mkdir -p "$SLOTS_SHARED_BY_EVERY_CHECKOUT"

run_job() {
  local job=$1 start=$SECONDS
  mkdir -p "$work/home-whose-runner-cache-only-this-job-opens/$job"
  if HOME="$work/home-whose-runner-cache-only-this-job-opens/$job" nice "$RUNNER" exec \
    -C "$work/repo" -W .forgejo/workflows/ci.yml -E pull_request -j "$job" \
    --container-opts "$CONTAINER_CAP_AS_ON_THE_RUNNER -v $work/repo:/ft-checkout-source:ro" \
    --env FT_CHECKOUT_SOURCE=/ft-checkout-source >"$work/$job.log" 2>&1; then
    echo "   $job green in $((SECONDS - start)) s"
  else
    echo "   $job FAILED in $((SECONDS - start)) s"
    echo "$job" >>"$work/failed"
  fi
}

run_job_in_a_free_slot() {
  local slot fd
  while :; do
    for slot in $(seq "$JOBS_AT_ONCE"); do
      exec {fd}>"$SLOTS_SHARED_BY_EVERY_CHECKOUT/$slot"
      if flock -n "$fd"; then
        run_job "$1"
        exec {fd}>&-
        return
      fi
      exec {fd}>&-
    done
    sleep 1
  done
}

running=0
for job in $jobs; do
  if [ "$running" -ge "$JOBS_AT_ONCE" ]; then
    wait -n
    running=$((running - 1))
  fi
  [ ! -s "$work/failed" ] || break
  echo "== $job"
  run_job_in_a_free_slot "$job" &
  running=$((running + 1))
done
wait

if [ -s "$work/failed" ]; then
  while read -r job; do
    echo "== $job's log, last 60 lines:"
    tail -60 "$work/$job.log"
    cp "$work/$job.log" "$failure_logs/ci-local-$job.log"
    echo "   whole log: $failure_logs/ci-local-$job.log"
  done <"$work/failed"
  die "$(tr '\n' ' ' <"$work/failed")failed on ${sha:0:9}"
fi

if [ -z "${*:-}" ]; then
  echo "$tree" >>"$stamps"
  echo "all green on ${sha:0:9}: tools/pr.sh draft may push it"
fi
