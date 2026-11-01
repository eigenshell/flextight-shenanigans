#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# ftpoc.exe from Linux with mingw: runs build.bat's own mingw line, so the
# source list lives in one place. MINGW_CC overrides the compiler.
set -eu
cd "$(dirname "$0")"
line=$(tr -d '\r' < build.bat | grep -v '^REM' |
       grep -m1 'i686-w64-mingw32-gcc ' | sed 's/^ *//')
[ -n "$line" ] || { echo "build_mingw: no mingw line in build.bat" >&2; exit 1; }
line=$(printf '%s\n' "$line" |
       sed -e 's|%LIBFT%|../../libft|g' -e 's|%DETAIL%|../detail|g' \
           -e 's|%FTIO%|../../ftio|g' -e 's|%SANCHO%|../../sancho|g' \
           -e 's|\\|/|g' \
           -e "s|^i686-w64-mingw32-gcc |${MINGW_CC:-i686-w64-mingw32-gcc} |")
echo "$line"
eval "$line"
