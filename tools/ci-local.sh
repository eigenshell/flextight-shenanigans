#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

SECONDS_AT_MOST=180
SECONDS_TO_STOP=2
STOPPED_BY_TIMEOUT=124
ONE_RUN_AT_A_TIME_LOCK=/run/user/$UID/ci-local.lock
LIMITS="--cpus=1 --memory=512m --memory-swap=512m"
CONTAINER=ft-suite
LINES_SHOWN_OF_A_RED_PART=60
TREE_KEPT_BUILT=ft-suite-tree
HARDWARE_GPU_DRIVERS_THE_CI_IMAGE_HAS_VULKAN_FOR="amdgpu i915 xe"
SYSFS_DRM=${SYSFS_DRM:-/sys/class/drm}

green() {
  env -u CI -u FT_GREEN_LEDGER "$(dirname "$0")/green.sh" "$@"
}

die() {
  echo "ci-local.sh: $*" >&2
  exit 1
}

usage() {
  echo "usage: tools/ci-local.sh [part...]" >&2
  echo "  runs the suite, tools/suite.sh, on HEAD's commit in one container:" >&2
  echo "  one core, 512 MB and $SECONDS_AT_MOST s for all of it, one run at a time on this machine;" >&2
  echo "  the container's tree stays built between runs, so a run builds only what changed;" >&2
  echo "  the first run on a machine builds everything and may take longer" >&2
  echo "  a part that was green once on this branch never runs there again" >&2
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

docker info >/dev/null 2>&1 || die "Docker refuses this user: log in again after joining \
the docker group, or run it as: echo tools/ci-local.sh | newgrp docker"
git diff --quiet HEAD || die "uncommitted changes: commit them, CI checks HEAD's commit"
tools/ci-image.sh local

parts=${*:-$(tools/suite.sh parts)}
gpu=$(hardware_gpus_least_vram_first | head -1)
gpu_left_out=""
if [ -n "$gpu" ]; then
  LIMITS+=" --device=$gpu"
elif [[ " $parts " == *" gpu "* ]]; then
  gpu_left_out="gpu SKIPPED, no hardware GPU here \
(drivers that count: $HARDWARE_GPU_DRIVERS_THE_CI_IMAGE_HAS_VULKAN_FOR)"
  [ $# -eq 0 ] || die "$gpu_left_out"
  parts=${parts/gpu/}
fi

exec {one_run}>"$ONE_RUN_AT_A_TIME_LOCK"
if ! flock -n "$one_run"; then
  echo "another run is under way on this machine: waiting for it to end"
  flock "$one_run"
fi
stop_the_container() {
  docker stop -t "$SECONDS_TO_STOP" "$CONTAINER" >/dev/null 2>&1 || true
  docker rm -f "$CONTAINER" >/dev/null 2>&1 || true
}
trap stop_the_container EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
stop_the_container

image=$(tools/ci-image.sh tag)
tree=$TREE_KEPT_BUILT-${image#*:}
limit="timeout -k $SECONDS_TO_STOP $((SECONDS_AT_MOST - 2 * SECONDS_TO_STOP))"
if ! docker volume inspect "$tree" >/dev/null 2>&1; then
  echo "first run on this machine: building everything, which may take longer than $SECONDS_AT_MOST s"
  limit=""
  docker volume ls -q --filter "name=^$TREE_KEPT_BUILT-" | xargs -r docker volume rm >/dev/null
fi
ledger=$(green ledger)
ledger_mount=()
[ -z "$ledger" ] || ledger_mount=(-v "$ledger:/green-ledger" -e FT_GREEN_LEDGER=/green-ledger)

log=$(mktemp -t ci-local.XXXXXX)
SECONDS=0
run_the_suite() {
  set -o pipefail
  docker run --name "$CONTAINER" --init $LIMITS "${ledger_mount[@]}" \
    -e FT_GREEN_PROGRAMS=/suite/.git/green-programs \
    -v "$tree:/suite" -v "$(git rev-parse --path-format=absolute --git-common-dir):/source.git:ro" \
    "$image" bash -euc '
      git config --global --add safe.directory "*"
      git init -q /suite
      cd /suite
      git fetch -q /source.git "+refs/remotes/origin/main:refs/remotes/origin/main" "$0"
      git checkout -q --force --detach "$0"
      git clean -fdq
      exec "$@"' "$(git rev-parse HEAD)" $limit tools/suite.sh $parts 2>&1 |
    tee "$log" | sed -un '/^== /p'
}
run_the_suite &
status=0
wait $! || status=$?
[ "$status" != "$STOPPED_BY_TIMEOUT" ] ||
  echo "the run went over time: it has $SECONDS_AT_MOST s; the next run goes on with what was not green yet"
echo "the suite took $SECONDS s of $SECONDS_AT_MOST"
if [ "$status" != 0 ]; then
  for part in $(sed -n 's/^== \([a-z]*\) RED.*/\1/p' "$log"); do
    echo "---- $part, its last $LINES_SHOWN_OF_A_RED_PART lines:"
    sed -n "/^== $part\$/,/^== $part RED/p" "$log" | tail -n "$LINES_SHOWN_OF_A_RED_PART"
  done
  die "red on $(git rev-parse --short=9 HEAD); the whole log: $log"
fi
rm "$log"
if [ $# -eq 0 ]; then
  green record "every job"
  echo "every job has been green on this branch: tools/pr.sh draft may push it"
  [ -z "$gpu_left_out" ] || echo "$gpu_left_out"
fi
