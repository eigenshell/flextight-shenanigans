#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
echo '/* SPDX-License-Identifier: GPL-2.0-or-later */'
echo '#include "qx_cli_dust_wgsl.h"'
for shader in "$@"; do
  name=$(basename "$shader" .wgsl)
  printf 'static const char %s_wgsl[] = {\n' "$name"
  sed -e '1d' "$shader" | od -An -tu1 -v | tr -s ' \n' '  ' |
    sed -e 's/^ //' -e 's/ $//' -e 's/ /, /g' | fold -s -w 76
  printf '%s\n' ', 0};'
done
echo 'const qx_cli_dust_wgsl qx_cli_dust_wgsl_files[] = {'
for shader in "$@"; do
  name=$(basename "$shader" .wgsl)
  printf '  {"%s", %s_wgsl},\n' "$name" "$name"
done
echo '};'
printf 'const uint32_t qx_cli_dust_wgsl_file_count = %d;\n' "$#"
