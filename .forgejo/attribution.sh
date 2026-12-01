#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

tool_attribution='claude\.ai/code|co-authored-by:.*(claude|anthropic)|generated (with|by) .*claude|claude-session:|noreply@anthropic\.com'
if grep -qiE "$tool_attribution"; then
  echo "attribution line found: drop Co-Authored-By/Generated with Claude/Claude-Session from the commit message or PR description" >&2
  exit 1
fi
