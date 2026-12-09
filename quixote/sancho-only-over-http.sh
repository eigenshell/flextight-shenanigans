#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
quixote=${1:-$root/quixote}
sancho=${2:-$root/sancho}

sancho_header_names=$(
  for h in "$sancho"/*/*.h; do
    [ -f "$h" ] && basename "$h"
  done | sort -u
)
browser_platform_names=$(
  for f in "$sancho"/browser/www/*.js; do
    [ -f "$f" ] && basename "$f"
  done
  echo ftwebd_browser
  echo scan_server_bridge
)

found=
for f in "$quixote"/engine/*.[ch] "$quixote"/engine/test/*.[ch] \
         "$quixote"/cli/*.[ch] "$quixote"/cli/test/*.[ch]; do
  [ -f "$f" ] || continue
  for h in $(sed -n -E 's/^[[:space:]]*#[[:space:]]*include[[:space:]]*[<"]([^">]*)[">].*/\1/p' "$f"); do
    if echo "$sancho_header_names" | grep -Fxq "${h##*/}" &&
       [ ! -f "$quixote/engine/${h##*/}" ] && [ ! -f "$quixote/cli/${h##*/}" ] &&
       [ ! -f "$root/libft/$h" ] &&
       ! ls "$root"/libft/*/"${h##*/}" >/dev/null 2>&1; then
      found="$found
${f#"$root"/} includes $h, a Sancho header"
    fi
  done
done
for mk in "$quixote"/engine/Makefile "$quixote"/engine/*.mk \
          "$quixote"/cli/Makefile; do
  [ -f "$mk" ] || continue
  if grep -nE '(^|[^[:alnum:]_])sancho/' "$mk" >/dev/null; then
    found="$found
$(grep -nE '(^|[^[:alnum:]_])sancho/' "$mk" | sed "s|^|${mk#"$root"/}:|"): builds with Sancho's code"
  fi
done
for f in "$quixote"/cli/*.[ch] "$quixote"/cli/test/*.[ch] "$quixote"/cli/Makefile; do
  [ -f "$f" ] || continue
  if grep -nE 'io_scsi|io_host' "$f" >/dev/null; then
    found="$found
$(grep -nE 'io_scsi|io_host' "$f" | sed "s|^|${f#"$root"/}:|"): names the SCSI driver"
  fi
done
for name in $browser_platform_names; do
  hits=$(grep -rnF --include='*.js' --include='*.html' --include='*.mjs' "$name" "$quixote/www" || true)
  [ -n "$hits" ] || continue
  found="$found
$(echo "$hits" | sed "s|^$root/||"): names the browser platform's $name"
done

if [ -z "$found" ]; then
  echo "sancho-only-over-http: the page and qx reach Sancho only through its HTTP API"
  exit 0
fi

echo "$found" | sed '/^$/d'
cat >&2 <<'EOF'

sancho-only-over-http: Quixote reached into Sancho (above). Quixote's
wasm, scripts and command line (qx) never link or call Sancho code nor
the SCSI driver: they talk to Sancho
over the HTTP API it serves on Linux, Windows, the Pico and the browser
demo, so it behaves the same on each. Call the route instead (api() in the page,
sancho/posix/README.md lists them); a missing answer is a new route in
sancho/api/. A test that pins a format both share pins its literal bytes,
on each side. Only tools/site/build.py puts the browser platform's bundle
beside the page.
EOF
exit 1
