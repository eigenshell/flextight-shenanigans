#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
grep -HsE '^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]' "$@" |
  sed -n -E 's/^([^:]*):[^<"]*[<"]([^">]*)[">].*/\1 \2/p'
