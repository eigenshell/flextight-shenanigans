#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

WAIT_SECONDS=600
uf2=${1:?usage: flash_when_bootsel.sh FILE.uf2}

for _ in $(seq 1 "$WAIT_SECONDS"); do
  if [ -e /dev/disk/by-label/RP2350 ]; then
    dev=$(readlink -f /dev/disk/by-label/RP2350)
    mountpoint=$(findmnt -n -S "$dev" -o TARGET || true)
    if [ -z "$mountpoint" ]; then
      udisksctl mount -b "$dev" >/dev/null
      mountpoint=$(findmnt -n -S "$dev" -o TARGET)
    fi
    cp "$uf2" "$mountpoint/" && sync
    echo "flashed $(date +%T)"
    exit 0
  fi
  sleep 1
done
echo "no BOOTSEL drive in $WAIT_SECONDS s" >&2
exit 1
