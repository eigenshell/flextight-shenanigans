#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Load the atlas tables (build.py --csv DIR) into codeatlas.* in one
# transaction: readers see the old atlas or the new one, never half.
# Usage: ATLAS_PG_URL=postgresql://codeatlas:...@host/solar_dw load_pg.sh DIR
set -euo pipefail
dir=${1:?usage: load_pg.sh DIR}
: "${ATLAS_PG_URL:?ATLAS_PG_URL is not set}"
cd "$dir"
psql "$ATLAS_PG_URL" -v ON_ERROR_STOP=1 -q <<'SQL'
BEGIN;
TRUNCATE codeatlas.meta, codeatlas.blocks, codeatlas.files, codeatlas.functions, codeatlas.calls;
\copy codeatlas.meta FROM 'meta.csv' CSV HEADER
\copy codeatlas.blocks FROM 'blocks.csv' CSV HEADER
\copy codeatlas.files FROM 'files.csv' CSV HEADER
\copy codeatlas.functions FROM 'functions.csv' CSV HEADER
\copy codeatlas.calls FROM 'calls.csv' CSV HEADER
COMMIT;
SQL
echo "codeatlas: $(wc -l < functions.csv) functions loaded"
