#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
echo '// SPDX-License-Identifier: GPL-2.0-or-later'
echo '"use strict";'
echo 'self.QxDustWgsl = {'
for shader in "$@"; do
  name=$(basename "$shader" .wgsl)
  printf '  %s: `' "$name"
  sed -e '1d' -e 's/[\\`$]/\\&/g' "$shader"
  echo '`,'
done
echo '};'
