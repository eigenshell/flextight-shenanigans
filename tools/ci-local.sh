#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

JOBS_LONGEST_FIRST="gpu sanitize pytest pico page browser model format hygiene lint"
JOBS_AT_ONCE=${CI_LOCAL_JOBS_AT_ONCE:-3}
SLOTS_SHARED_BY_EVERY_CHECKOUT=${XDG_RUNTIME_DIR:-$HOME/.cache}/ci-local-slots
CONTAINER_CAP_AS_ON_THE_RUNNER="--memory=4g --memory-swap=4g --cpus=2"
GPU_WORKFLOW_IN_PLACE_OF_ONE_CI_YML_JOB=(-j "")
HARDWARE_GPU_DRIVERS_THE_CI_IMAGE_HAS_VULKAN_FOR="amdgpu i915 xe"
SYSFS_DRM=${SYSFS_DRM:-/sys/class/drm}
RUNNER=$(command -v forgejo-runner || echo "$HOME/.local/bin/forgejo-runner")

green() {
  env -u CI -u FT_GREEN_LEDGER "$(dirname "$0")/green.sh" "$@"
}

die() {
  echo "ci-local.sh: $*" >&2
  exit 1
}

usage() {
  echo "usage: tools/ci-local.sh [job...]" >&2
  echo "  runs ci.yml's pull_request jobs and gpu.yml (job name: gpu) on HEAD's commit in Docker," >&2
  echo "  $JOBS_AT_ONCE at once on this machine" >&2
  echo "  (CI_LOCAL_JOBS_AT_ONCE); a job that was green once on this branch never runs there again" >&2
  echo "  gpu runs on the hardware GPU with the least VRAM; without one, a full run says it was skipped." >&2
  echo "  A full run leaves out gpu.yml's page end to end (3 minutes): tools/ci-local.sh gpu runs that too" >&2
  exit 2
}

case "${1:-}" in -h | --help) usage ;; esac

hardware_gpus_least_vram_first() {
  local node driver vram_bytes
  for node in "$SYSFS_DRM"/renderD*; do
    driver=$(basename "$(readlink -f "$node/device/driver")")
    [[ " $HARDWARE_GPU_DRIVERS_THE_CI_IMAGE_HAS_VULKAN_FOR " == *" $driver "* ]] || continue
    vram_bytes=$(cat "$node/device/mem_info_vram_total" 2>/dev/null || echo 0)
    echo "$vram_bytes /dev/dri/$(basename "$node")"
  done | sort -n | cut -d' ' -f2
}

named_jobs=${*:-}

name_in_ledger() {
  if [ "$1" = gpu ] && [ -n "$named_jobs" ]; then
    echo "job gpu with the page end to end"
  else
    echo "job $1"
  fi
}

was_green_before() {
  green has "$(name_in_ledger "$1")" ||
    { [ "$1" = gpu ] && green has "job gpu with the page end to end"; }
}

jobs_not_green_yet() {
  local job
  for job in $1; do
    if was_green_before "$job"; then
      echo "   $job was green before on this branch: not run again" >&2
    else
      echo "$job"
    fi
  done
}

say_every_job_is_green() {
  [ -z "$named_jobs" ] || return 0
  green record "every job"
  echo "every job has been green on this branch: tools/pr.sh draft may push it"
  echo "$gpu_left_out"
}

[ -x "$RUNNER" ] || die "no forgejo-runner: install v13.2.0 into ~/.local/bin"
docker info >/dev/null 2>&1 || die "Docker refuses this user: log in again after joining \
the docker group, or run it as: echo tools/ci-local.sh | newgrp docker"
git diff --quiet HEAD || die "uncommitted changes: commit them, CI checks HEAD's commit"

repo=$(git rev-parse --show-toplevel)
ledger=$(green ledger)
sha=$(git rev-parse HEAD)
jobs=${*:-$JOBS_LONGEST_FIRST}
gpu=$(hardware_gpus_least_vram_first | head -1)
gpu_left_out="gpu ran without the page end to end, which tools/ci-local.sh gpu runs too"
[ -n "$named_jobs" ] || GPU_WORKFLOW_IN_PLACE_OF_ONE_CI_YML_JOB+=(--env FT_PAGE_END_TO_END=skip)
if [ -n "$gpu" ]; then
  CONTAINER_CAP_AS_ON_THE_RUNNER+=" --device=$gpu"
elif [[ " $jobs " == *" gpu "* ]]; then
  gpu_left_out="gpu SKIPPED, no hardware GPU here \
(drivers that count: $HARDWARE_GPU_DRIVERS_THE_CI_IMAGE_HAS_VULKAN_FOR)"
  [ -z "$named_jobs" ] || die "$gpu_left_out"
  jobs=${JOBS_LONGEST_FIRST/gpu/}
  echo "== $gpu_left_out"
fi

jobs=$(jobs_not_green_yet "$jobs")
if [ -z "$jobs" ]; then
  say_every_job_is_green
  exit 0
fi

work=$(mktemp -d -t ci-local.XXXXXX)
failure_logs=${TMPDIR:-/tmp}
trap 'rm -rf "$work"' EXIT
git clone -q "$repo" "$work/repo"
git -C "$work/repo" fetch -q "$repo" "+refs/remotes/origin/main:refs/remotes/origin/main"
git -C "$work/repo" -c advice.detachedHead=false checkout -q --detach "$sha"
(cd "$work/repo" && tools/ci-image.sh local)

mkdir "$work/workflows"
for workflow in ci gpu; do
  sed "s/^name: .*/&-$(basename "$work")/" "$work/repo/.forgejo/workflows/$workflow.yml" \
    >"$work/workflows/$workflow.yml"
done

mkdir -p "$SLOTS_SHARED_BY_EVERY_CHECKOUT"

LEDGER_IN_THE_CONTAINER=()
ledger_mount=""
if [ -n "$ledger" ]; then
  ledger_mount="-v $ledger:/green-ledger"
  LEDGER_IN_THE_CONTAINER=(--env FT_GREEN_LEDGER=/green-ledger)
fi

runner_exec() {
  local job=$1
  shift
  [ "$job" != gpu ] ||
    set -- "$@" -W "$work/workflows/gpu.yml" "${GPU_WORKFLOW_IN_PLACE_OF_ONE_CI_YML_JOB[@]}"
  nice "$RUNNER" exec "$@"
}

run_job() {
  local job=$1 start=$SECONDS
  mkdir -p "$work/home-whose-runner-cache-only-this-job-opens/$job"
  if HOME="$work/home-whose-runner-cache-only-this-job-opens/$job" runner_exec "$job" \
    -C "$work/repo" -W "$work/workflows/ci.yml" -E pull_request -j "$job" \
    --container-opts "$CONTAINER_CAP_AS_ON_THE_RUNNER -v $work/repo:/ft-checkout-source:ro $ledger_mount" \
    "${LEDGER_IN_THE_CONTAINER[@]}" --env FT_CHECKOUT_SOURCE=/ft-checkout-source >"$work/$job.log" 2>&1; then
    green record "$(name_in_ledger "$job")"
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

say_every_job_is_green
