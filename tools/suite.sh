#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

LOCAL_PARTS="format hygiene lint model sanitize pytest gpu page browser pico"
FORGEJO_ONLY_PARTS="build windows"
SANITIZED="-std=c99 -O1 -g1 -D_FORTIFY_SOURCE=3 -fno-omit-frame-pointer \
-fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Wpedantic"
OUR_TREE='^(sancho|libft|quixote)/[^ :]+:[0-9]+(:[0-9]+)?: '
MEMORY_EVENTS=/sys/fs/cgroup/memory.events

usage() {
  echo "usage: tools/suite.sh parts | <part...>" >&2
  echo "  runs the parts one after another in this tree, in the CI image; tools/ci-local.sh and Forgejo call it" >&2
  echo "  parts: $LOCAL_PARTS; on Forgejo alone: $FORGEJO_ONLY_PARTS" >&2
  exit 2
}

cd "$(dirname "$0")/.."
export CMAKE_BUILD_PARALLEL_LEVEL=1
export PICO_BUILD=${PICO_BUILD:-$PWD/sancho/pico/build}
export MBEDTLS_36_DIR=${MBEDTLS_36_DIR:-${PICO_SDK_PATH:-}/lib/mbedtls}
logs=$(mktemp -d)
trap 'rm -rf "$logs"' EXIT

without_warnings() {
  local pattern=$1 clean=$2 log
  shift 2
  log=$(mktemp -p "$logs")
  "$@" 2>&1 | tee "$log"
  if sed "s|^$PWD/||" "$log" | grep -En "$pattern"; then
    echo "::error::the build printed warnings: $*"
    eval "$clean"
    return 1
  fi
}

cpus() {
  local quota period
  read -r quota period </sys/fs/cgroup/cpu.max
  if [ "$quota" = max ]; then nproc; else echo $((quota / period)); fi
}

part_format() {
  git ls-files -z '*.c' '*.h' |
    xargs -0 uvx --offline "clang-format==$CLANG_FORMAT_VERSION" --dry-run -Werror
}

part_hygiene() {
  local range=origin/main..HEAD
  if [ -n "${BEFORE:-}" ] && git cat-file -e "$BEFORE^{commit}" 2>/dev/null; then
    range="$BEFORE..HEAD"
  fi
  .forgejo/hygiene.sh "$range"
  bash <(git show origin/main:.forgejo/ram-ceiling.sh) check origin/main
  tools/ci-image.sh check
  python3 .forgejo/comments.py check
  quixote/lint-timers.sh
  quixote/sancho-only-over-http.sh
  python3 .forgejo/codenames.py
  .forgejo/server-name.sh tree
}

part_lint() {
  make -C quixote/lint
  make -C quixote/lint first-packet
}

part_model() {
  make -C tests/tla check
  make -C tests/tla check-guard-matters
}

part_sanitize() {
  export CFLAGS="$SANITIZED"
  make -C sancho test
  make -C sancho/posix test
  make -C sancho/pico/test sanitize
  make -C quixote/cli test
  make -C libft test
  make -C quixote/engine test
}

part_pytest() {
  local workers
  workers=$(cpus)
  [ "$workers" -gt 1 ] || workers=0
  uv sync -q --extra test
  uv run --extra test pytest -q -p no:cacheprovider -n "$workers" tests --ignore tests/test_gpu.py
}

part_gpu() {
  uv sync -q --extra test
  FT_TEST_GPU=1 WGPU_NATIVE_DIR=$(echo /opt/wgpu-native-*) \
    uv run --extra test pytest -q -p no:cacheprovider -n 0 -m "not tools" -rs tests/test_gpu.py
}

part_page() {
  make -C tools/page check
  make -C tools/page check-fails-on-a-broken-map
  make -C quixote/checks node
}

part_browser() {
  eval "$(VDS_SITE_DEPS="$(dirname "$WASI_SDK")" tools/site/deps.sh)"
  export ASYNCIFIED_OPTIMISATION=-O0
  without_warnings warning: "make -C sancho/browser clean" make -C sancho/browser
  make -C sancho/browser test
  node sancho/browser/test/test_page_bridge.mjs wasm
}

part_pico() {
  make -C sancho/posix ram-budget
  without_warnings warning: "make -C quixote/engine clean" make -C quixote/engine www
  cmake -S sancho/pico -B "$PICO_BUILD" -G Ninja \
    -DPICO_SDK_PATH="$PICO_SDK_PATH" -Dpicotool_DIR="$PICOTOOL/picotool"
  without_warnings "${OUR_TREE}warning:" 'rm -rf "$PICO_BUILD"' \
    cmake --build "$PICO_BUILD"
  test -s "$PICO_BUILD/sancho_pico.uf2"
  python3 .forgejo/flash_budget_issue.py "$PICO_BUILD/flash_budget.json" --dry-run
}

part_build() {
  without_warnings warning: "make clean" make
  without_warnings warning: "make -C quixote/engine clean" make -C quixote/engine wasm
  without_warnings warning: "make -C libft clean" make -C libft tests layering
}

part_windows() {
  apt-get update -q
  apt-get install -yq --no-install-recommends gcc-mingw-w64-i686
  without_warnings warning: "make -C sancho/windows clean" make -C sancho/windows
  test -s sancho/windows/ftwebd.exe
  test -s sancho/windows/ftwebd_simulated.exe
}

killed_for_memory() {
  awk '/^oom_kill / { print $2 }' "$MEMORY_EVENTS" 2>/dev/null || echo 0
}

[ $# -gt 0 ] || usage
if [ "$*" = parts ]; then
  echo "$LOCAL_PARTS"
  exit
fi
for part; do
  [[ " $LOCAL_PARTS $FORGEJO_ONLY_PARTS " == *" $part "* ]] || usage
done

part=""
trap 'echo "== $part RED: stopped, the time is over"; exit 143' TERM
red=""
for part; do
  if tools/green.sh has "job $part"; then
    echo "== $part was green before on this branch: not run again"
    continue
  fi
  echo "== $part"
  start=$SECONDS
  kills=$(killed_for_memory)
  (set -eu -o pipefail; "part_$part") &
  if wait $! && [ "$(killed_for_memory)" = "$kills" ]; then
    tools/green.sh record "job $part"
    echo "== $part green in $((SECONDS - start)) s"
  else
    red+=" $part"
    echo "== $part RED after $((SECONDS - start)) s"
    [ "$(killed_for_memory)" = "$kills" ] || echo "== $part was killed for memory"
  fi
done
[ -z "$red" ] || { echo "== red:$red"; exit 1; }
