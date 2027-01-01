#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

JOBS_LONGEST_FIRST="pytest-engine sanitize sanitize-engine pytest-qx gpu pytest pico page browser model format hygiene lint"
JOBS_AT_ONCE=14
SECONDS_AT_MOST=180
SECONDS_TO_STOP=10
STOPPED_BY_TIMEOUT=124
KILLED_BY_TIMEOUT=137
ONE_RUN_AT_A_TIME_LOCK=/run/user/$UID/ci-local.lock
CONTAINER_CAP="--memory=512m --memory-swap=512m --cpus=1"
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
  echo "  runs ci.yml's jobs but build and windows, and gpu.yml (job name: gpu), on HEAD's commit in Docker," >&2
  echo "  $JOBS_AT_ONCE at once on this machine at most, each in 512 MB and on one core;" >&2
  echo "  the run has $SECONDS_AT_MOST s: $SECONDS_TO_STOP s before that what still runs is stopped, and the run fails;" >&2
  echo "  a job that was green once on this branch never runs there again" >&2
  echo "  gpu runs on the hardware GPU with the least VRAM; without one, a full run says it was skipped." >&2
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

jobs_not_green_yet() {
  local job
  for job in $1; do
    if green has "job $job"; then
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
  [ -z "$gpu_left_out" ] || echo "$gpu_left_out"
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
gpu_left_out=""
if [ -n "$gpu" ]; then
  CONTAINER_CAP+=" --device=$gpu"
elif [[ " $jobs " == *" gpu "* ]]; then
  gpu_left_out="gpu SKIPPED, no hardware GPU here \
(drivers that count: $HARDWARE_GPU_DRIVERS_THE_CI_IMAGE_HAS_VULKAN_FOR)"
  [ -z "$named_jobs" ] || die "$gpu_left_out"
  jobs=${JOBS_LONGEST_FIRST/gpu/}
  echo "== $gpu_left_out"
fi

leave_out_green_jobs() {
  jobs=$(jobs_not_green_yet "$jobs")
  [ -z "$jobs" ] || return 0
  say_every_job_is_green
  exit 0
}
leave_out_green_jobs

work=$(mktemp -d -t ci-local.XXXXXX)
failure_logs=${TMPDIR:-/tmp}
has_the_machine=""

remove_containers_of_local_runs() {
  docker ps -aq --filter label=ci-local | xargs -r docker rm -f >/dev/null || true
}

clean_up() {
  trap '' INT TERM
  local running
  while running=$(jobs -pr | paste -sd,) && [ -n "$running" ]; do
    pkill -P "$running" || true
    sleep 0.2
  done
  [ -z "$has_the_machine" ] || remove_containers_of_local_runs
  rm -rf "$work"
}
trap clean_up EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
git clone -q "$repo" "$work/repo"
git -C "$work/repo" fetch -q "$repo" "+refs/remotes/origin/main:refs/remotes/origin/main"
git -C "$work/repo" -c advice.detachedHead=false checkout -q --detach "$sha"
(cd "$work/repo" && tools/ci-image.sh local)

mkdir "$work/workflows"
for workflow in ci gpu; do
  sed "s/^name: .*/&-$(basename "$work")/" "$work/repo/.forgejo/workflows/$workflow.yml" \
    >"$work/workflows/$workflow.yml"
done

exec {one_run}>"$ONE_RUN_AT_A_TIME_LOCK"
if ! flock -n "$one_run"; then
  echo "another run is under way on this machine: waiting for it to end"
  flock "$one_run"
fi
has_the_machine=yes
remove_containers_of_local_runs
leave_out_green_jobs
SECONDS=0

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
  local seconds_left=$((SECONDS_AT_MOST - SECONDS_TO_STOP - SECONDS))
  [ "$seconds_left" -gt 0 ] || return "$STOPPED_BY_TIMEOUT"
  timeout -k $((SECONDS_TO_STOP / 2)) "$seconds_left" nice "$RUNNER" exec "$@"
}

kills_for_memory() {
  timeout 10 docker events --since "$2" --until "$(($(date +%s) + 1))" \
    --filter event=oom --filter "label=ci-local=$1" || echo "Docker did not say"
}

run_job() {
  local job=$1 start=$SECONDS began status=0 kills
  began=$(date +%s)
  mkdir -p "$work/home-whose-runner-cache-only-this-job-opens/$job"
  HOME="$work/home-whose-runner-cache-only-this-job-opens/$job" runner_exec "$job" \
    -C "$work/repo" -W "$work/workflows/ci.yml" -E workflow_dispatch -j "$job" \
    --container-opts "$CONTAINER_CAP --label=ci-local=$work/$job -v $work/repo:/ft-checkout-source:ro $ledger_mount" \
    "${LEDGER_IN_THE_CONTAINER[@]}" --env FT_CHECKOUT_SOURCE=/ft-checkout-source >"$work/$job.log" 2>&1 || status=$?
  kills=$(kills_for_memory "$work/$job" "$began")
  if [ "$kills" = "Docker did not say" ]; then
    echo "   $job FAILED: Docker did not say whether it was killed for memory"
  elif [ -n "$kills" ]; then
    echo "   $job was killed for memory after $((SECONDS - start)) s: it needs more than its 512 MB"
  elif [ "$status" = 0 ] && ! grep -q '^\[[^|]*Job succeeded$' "$work/$job.log"; then
    echo "   $job FAILED: the runner skipped it or knows no such job"
  elif [ "$status" = 0 ]; then
    green record "job $job"
    echo "   $job green in $((SECONDS - start)) s"
    touch "$work/$job.green"
    return
  elif [ "$status" = "$STOPPED_BY_TIMEOUT" ] || [ "$status" = "$KILLED_BY_TIMEOUT" ]; then
    echo "   $job went over time: stopped, the run has $SECONDS_AT_MOST s"
  else
    echo "   $job FAILED in $((SECONDS - start)) s"
  fi
  echo "$job" >>"$work/failed"
}

running=0
for job in $jobs; do
  if [ "$running" -ge "$JOBS_AT_ONCE" ]; then
    wait -n
    running=$((running - 1))
  fi
  [ ! -s "$work/failed" ] || break
  echo "== $job"
  run_job "$job" &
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

for job in $jobs; do
  [ -e "$work/$job.green" ] || die "$job ended without saying green or red"
done
echo "all jobs took $SECONDS s of $SECONDS_AT_MOST"
say_every_job_is_green
