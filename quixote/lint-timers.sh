#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The page waits on what knows, never on time. No bare timer in Quixote's
# page code (quixote/www: every .js and .html): setTimeout, setInterval,
# requestIdleCallback or a sleep() is refused outside the two modules
# that provide one:
#   retry.js  the one retry policy (retryPause, retryWaitMs)
#   clock.js  times the user sees (clockAfter, clockEvery) and the event
#             loop's turn (nextTurn)
# A comment line may name them. Run from anywhere; CI runs it on every
# push (.forgejo/workflows/ci.yml, the hygiene job). Exit 1 on a find.
set -eu
cd "$(dirname "$0")/www"

found=$(grep -nE '\b(setTimeout|setInterval|requestIdleCallback)[[:space:]]*\(|\bsleep[[:space:]]*\(' \
  --include='*.js' --include='*.html' -r . |
  grep -vE '^\./(retry|clock)\.js:' |
  grep -vE '^[^:]+:[0-9]+:[[:space:]]*(//|/?\*)' || true)

if [ -z "$found" ]; then
  echo "lint-timers: no bare timer in quixote/www"
  exit 0
fi

echo "$found" | sed 's|^\./|quixote/www/|'
cat >&2 <<'EOF'

lint-timers: a bare timer in the page (above). The page waits on what
knows, never on time; use the signal for what is awaited:
  the engine's calls done      ftIdle()               index.html
  the preview held             pvHeld(s)              review_preview.js
  Sancho's state (queue,       window events          review_queue.js
    session, microcode,          sancho:open, sancho:state,
    update)                      sancho:changed (detail: the part)
  a part of Sancho without     an sc_events_changed() call where its state
    an event yet                 changes (sancho/sc_events.h), then the above
  a task's scan data / spool   its events             stream.js (td.on,
                                                        SD.onspool, SD.onheld)
  a write to scan.json         its chain              scanSave() review_scan.js
  trying again after a         retryPause(failures)   retry.js
    failure
  a time the user sees         clockAfter, clockEvery clock.js
    (a countdown on screen)
  the next turn of the loop    nextTurn(fn)           clock.js
EOF
exit 1
