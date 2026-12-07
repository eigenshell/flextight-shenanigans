#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu
cd "$(dirname "$0")/www"

timer_call='\b(setTimeout|setInterval|requestIdleCallback)[[:space:]]*\(|\bsleep[[:space:]]*\('
in_timer_module='^\./(retry|clock)\.js:'
on_comment_line='^[^:]+:[0-9]+:[[:space:]]*(//|/?\*)'
found=$(grep -nE "$timer_call" \
  --include='*.js' --include='*.html' -r . |
  grep -vE "$in_timer_module" |
  grep -vE "$on_comment_line" || true)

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
    session, microcode,          scanner:open, scanner:state,
    update)                      scanner:changed (detail: the part)
  a part of Sancho without     an sc_events_changed() call where its state
    an event yet                 changes (sancho/api/sc_events.h), then the above
  a task's scan data / spool   its events             stream.js (td.on,
                                                        SD.onspool,
                                                        SD.onSpoolHeldByOtherTab)
  a write to scan.json         its chain              scanSave() review_scan.js
  trying again after a         retryPause(failures)   retry.js
    failure
  a time the user sees         clockAfter, clockEvery clock.js
    (a countdown on screen)
  the next turn of the loop    nextTurn(fn)           clock.js
EOF
exit 1
