#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
c_name() {
  printf '%s_%s' "$(basename "$(dirname "$1")")" "$(basename "$1" .wgsl)"
}
echo '/* SPDX-License-Identifier: GPL-2.0-or-later */'
echo '#include "qx_cli_wgsl.h"'
for shader in "$@"; do
  printf 'static const char %s_wgsl[] = {\n' "$(c_name "$shader")"
  sed -e '1d' "$shader" | od -An -tu1 -v | tr -s ' \n' '  ' |
    sed -e 's/^ //' -e 's/ $//' -e 's/ /, /g' | fold -s -w 76
  printf '%s\n' ', 0};'
done
echo 'const qx_cli_wgsl qx_cli_wgsl_files[] = {'
for shader in "$@"; do
  network=$(basename "$(dirname "$shader")")
  name=$(basename "$shader" .wgsl)
  printf '  {"%s/%s", %s_wgsl},\n' "$network" "$name" "$(c_name "$shader")"
done
echo '};'
printf 'const uint32_t qx_cli_wgsl_file_count = %d;\n' "$#"
